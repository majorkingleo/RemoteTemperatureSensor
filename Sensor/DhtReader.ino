// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "DhtReader.h"

#include "Logger.h"

#if defined(ARDUINO_ARCH_ESP32)
#include "driver/gpio.h"
#endif

namespace
{
  /*
   * Reads the data line. gpio_get_level() is the thin IDF level read; it skips
   * the periman bookkeeping of digitalRead() and keeps the pulse measurement
   * jitter small.
   */
  inline int read_line( unsigned pin )
  {
#if defined(ARDUINO_ARCH_ESP32)
    return gpio_get_level( (gpio_num_t)pin );
#else
    return digitalRead( pin );
#endif
  }

  /*
   * Waits until the line leaves 'level'. Returns false when the timeout is
   * exceeded. Microseconds only, no cycle counting, so the bound is real.
   */
  inline bool wait_while( unsigned pin, int level, unsigned long timeout_us )
  {
    const unsigned long start = micros();

    while( read_line( pin ) == level )
    {
      if( ( micros() - start ) > timeout_us )
      {
        return false;
      }
    }

    return true;
  }

  // interrupts are only disabled for the transfer itself, bounded to a few ms
  struct InterruptGuard
  {
    InterruptGuard() { noInterrupts(); }
    ~InterruptGuard() { interrupts(); }
  };
}

const char *DhtReader::result_name( Result result )
{
  switch( result )
  {
    case Result::OK:               return "ok";
    case Result::LINE_STUCK_LOW:   return "data line stuck low (short, or sensor without power)";
    case Result::NO_RESPONSE:      return "no response (check wiring and the 4.7-10 kOhm pullup)";
    case Result::RESPONSE_TIMEOUT: return "response pulses too long";
    case Result::BIT_TIMEOUT:      return "timeout in the middle of the transfer";
    case Result::CHECKSUM:         return "checksum mismatch";
  }

  return "unknown";
}

/*
 * Human readable summary of the last transaction. Used for the retry warnings
 * and on the status page, so a wiring vs timing problem can be told apart
 * without a logic analyser.
 */
String DhtReader::describe( const Reading & r )
{
  String out = result_name( r.last_result );

  switch( r.last_result )
  {
    case Result::OK:
      out = String( "responded after " ) + String( r.last_response_us ) + " us, "
            "bit timing margin " + String( r.last_min_margin_us ) + " us";
      break;

    case Result::LINE_STUCK_LOW:
      out += ": check the sensor power and the data line";
      break;

    case Result::NO_RESPONSE:
      out += String( ", line stayed high for " ) + String( r.last_pulse_us ) +
             " us after the start signal";
      break;

    case Result::RESPONSE_TIMEOUT:
      out += String( ", " ) + r.last_phase + " was longer than " +
             String( r.last_pulse_us ) + " us (weak pullup, long wire?)";
      break;

    case Result::BIT_TIMEOUT:
      out += String( " at bit " ) + String( r.last_failed_bit ) +
             " (" + r.last_phase + "), " + String( r.last_bits_received ) +
             " bits received, " + String( r.last_pulse_us ) + " us";
      break;

    case Result::CHECKSUM:
      out += String( " got 0x" ) + String( r.last_checksum_got, HEX ) +
             " expected 0x" + String( r.last_checksum_calc, HEX ) +
             ", bit timing margin " + String( r.last_min_margin_us ) + " us";
      break;
  }

  return out;
}

void DhtReader::begin()
{
  // the compile time pin assignment, indexed by sensor number
  static const unsigned pins[] = { PIN_DHT22_0, PIN_DHT22_1 };

  static_assert( SENSOR_COUNT <= sizeof( pins ) / sizeof( pins[0] ),
                 "SENSOR_COUNT is larger than the pin table" );

  sensors.assign( SENSOR_COUNT, SensorState() );

  for( unsigned i = 0; i < sensors.size(); i++ )
  {
    sensors[i].pin = pins[i];
    sensors[i].enabled = true;
  }

  // set_power() also drives the data pins, so the pins must be known first
  pinMode( PIN_DHT_POWER, OUTPUT );
  set_power( true );

  for( unsigned i = 0; i < sensors.size(); i++ )
  {
    pinMode( sensors[i].pin, INPUT_PULLUP );

    LOG.info( String( "DHT22 " ) + String( i ) + " on GPIO" + String( sensors[i].pin ) );
  }

  LOG.info( String( "DHT22 sensors configured: " ) + String( sensors.size() ) );

  state = State::SETTLE;
  deadline = millis() + DHT_POWER_ON_SETTLE_MS;
}

/*
 * Non blocking state machine. A single transaction blocks for a few
 * milliseconds at most, everything around it is deadline based.
 */
void DhtReader::run()
{
  if( !any_enabled() )
  {
    return;
  }

  const unsigned long now = millis();

  switch( state )
  {
    case State::SETTLE:
      if( now < deadline )
      {
        return;
      }
      next_sensor = 0;
      cycle_start = now;
      state = State::READ_NEXT;
      return;

    case State::READ_NEXT:
      while( next_sensor < sensors.size() && !sensors[next_sensor].enabled )
      {
        next_sensor++;
      }

      if( next_sensor >= sensors.size() )
      {
        state = State::CYCLE_WAIT;
        deadline = cycle_start + DHT_SAMPLE_INTERVAL_MS;
        return;
      }

      read_sensor( next_sensor, now );
      next_sensor++;
      state = State::GAP;
      deadline = millis() + DHT_SENSOR_GAP_MS;
      return;

    case State::GAP:
      if( now < deadline )
      {
        return;
      }
      state = State::READ_NEXT;
      return;

    case State::CYCLE_WAIT:
      if( now < deadline )
      {
        return;
      }
      start_power_cycle( now );
      return;

    case State::POWER_OFF:
      if( now < deadline )
      {
        return;
      }

      set_power( true );

      // the sensors were power cycled: give them a fresh chance
      for( unsigned i = 0; i < sensors.size(); i++ )
      {
        sensors[i].failures = 0;
      }

      state = State::SETTLE;
      deadline = now + DHT_POWER_ON_SETTLE_MS;
      return;
  }
}

void DhtReader::read_sensor( unsigned sensor, unsigned long now )
{
  SensorState &s = sensors[sensor];
  Reading &r = s.reading;

  if( s.disabled )
  {
    if( now < s.reprobe_after )
    {
      return;
    }

    // re-probe window: give the sensor another chance
    s.disabled = false;
    s.never_answered = 0;

    LOG.info( String( "sensor " ) + String( sensor ) + " re-probing" );
  }

  r.last_result = read_raw( s.pin, r );

  if( r.last_result != Result::OK )
  {
    if( s.failures == 0 )
    {
      s.down_since = now;
      s.power_cycles_at_run_start = power_cycles;
      s.power_cycle_warning_done = false;
    }

    s.failures++;
    r.valid = false;

    if( !s.ever_valid )
    {
      s.never_answered++;
    }

    const String head = String( "sensor " ) + String( sensor ) + " read failed (" +
                        String( s.failures ) + "/" +
                        String( DHT_FAILURES_BEFORE_RESET ) + "): ";

    // attempt 1 only gets the plain reason (a single glitch is not worth a
    // wall of numbers), every retry adds the timings so the cause is visible
    if( s.failures == 1 )
    {
      LOG.warn( head + result_name( r.last_result ) );
    }
    else
    {
      LOG.warn( head + describe( r ) );
    }

    if( !s.ever_valid && s.never_answered >= DHT_NEVER_ANSWERED_READS )
    {
      s.disabled = true;
      s.reprobe_after = now + DHT_REPROBE_MS;

      LOG.warn( String( "sensor " ) + String( sensor ) + " never answered, disabling it; "
                "check wiring and the pullup. next try in " +
                String( DHT_REPROBE_MS / 1000 ) + " s" );
    }

    return;
  }

  if( s.disabled || s.never_answered > 0 )
  {
    LOG.info( String( "sensor " ) + String( sensor ) + " is answering again" );
  }

  // a sensor that was failing and is back: this is the line that tells whether
  // power cycling helped at all
  if( s.failures > 0 )
  {
    LOG.info( String( "sensor " ) + String( sensor ) + " recovered after " +
              String( ( now - s.down_since ) / 1000 ) + " s and " +
              String( power_cycles - s.power_cycles_at_run_start ) +
              " power cycle(s)" );
  }

  r.valid = true;
  r.updated_at = now;

  s.failures = 0;
  s.never_answered = 0;
  s.ever_valid = true;
}

/*
 * Only power cycles a sensor that worked before. A sensor that never answered
 * is handled by the disable/re-probe logic in read_sensor().
 */
void DhtReader::start_power_cycle( unsigned long now )
{
  for( unsigned i = 0; i < sensors.size(); i++ )
  {
    SensorState &s = sensors[i];

    if( !s.enabled || s.disabled || s.failures < DHT_FAILURES_BEFORE_RESET || !s.ever_valid )
    {
      continue;
    }

    LOG.warn( String( "sensor " ) + String( i ) + " keeps failing, power cycling" );

    power_cycles++;
    set_power( false );

    const unsigned cycles_in_run = power_cycles - s.power_cycles_at_run_start;

    if( !s.power_cycle_warning_done && cycles_in_run >= DHT_POWER_CYCLE_WARN_AFTER )
    {
      s.power_cycle_warning_done = true;

      LOG.warn( String( "sensor " ) + String( i ) + ": still silent after " +
                String( cycles_in_run ) + " power cycles - the power switch may not "
                "actually cut the sensor supply" );
    }

    state = State::POWER_OFF;
    deadline = now + DHT_POWER_OFF_MS;
    return;
  }

  // everything ok, start the next cycle
  cycle_start = now;
  next_sensor = 0;
  state = State::READ_NEXT;
}

/*
 * Switches the sensor supply and - just as important - the data lines.
 *
 * DHT22 modules carry a 10 kOhm pullup from DATA to VCC. With the supply
 * switched off but DATA still pulled up, the sensor is fed through that path
 * and never really loses power: measured 3.26 V on a sensor whose switch was
 * supposedly open, which is why power cycling did not clear a lockup at all.
 * Holding DATA low while the supply is off removes that path.
 */
void DhtReader::set_power( bool on )
{
  digitalWrite( PIN_DHT_POWER, on ? HIGH : LOW );

  for( const SensorState &s : sensors )
  {
    if( on )
    {
      pinMode( s.pin, INPUT_PULLUP );
      continue;
    }

    // drive the line low instead of leaving the pullup to phantom-power the
    // sensor through DATA -> VCC
    digitalWrite( s.pin, LOW );
    pinMode( s.pin, OUTPUT );
  }
}

/*
 * One transaction: start signal, wait for the response, then 40 bits.
 *
 * Bit 0 and bit 1 differ by the length of the high pulse (~27 us vs ~70 us),
 * so 50 us is a safe threshold. Interrupts are disabled for the transfer so a
 * WiFi interrupt cannot stretch a pulse; all waits have a microsecond bound, so
 * the section stays a few milliseconds even when the sensor stops in the
 * middle of a transfer.
 */
DhtReader::Result DhtReader::read_raw( unsigned pin, Reading &reading )
{
  uint8_t data[5] = { 0, 0, 0, 0, 0 };

  // the line must idle high, otherwise the sensor has no power or the data
  // line is shorted to ground
  pinMode( pin, INPUT_PULLUP );

  if( read_line( pin ) == 0 )
  {
    return Result::LINE_STUCK_LOW;
  }

  // start signal: hold the line low for >= 1 ms, then release it.
  // Set the latch before switching to output so the line never glitches high.
  digitalWrite( pin, LOW );
  pinMode( pin, OUTPUT );
  delayMicroseconds( DHT_START_LOW_US );
  pinMode( pin, INPUT_PULLUP );

  Result result = Result::OK;

  {
    InterruptGuard guard;

    // the sensor answers with ~80 us low, then ~80 us high. A missing sensor
    // never pulls the line low and ends up in NO_RESPONSE.
    unsigned long phase_start = micros();

    if( !wait_while( pin, 1, DHT_RESPONSE_TIMEOUT_US ) )
    {
      reading.last_phase = "response wait";
      reading.last_pulse_us = micros() - phase_start;
      result = Result::NO_RESPONSE;
    }
    else
    {
      reading.last_response_us = micros() - phase_start;

      phase_start = micros();
      const bool low_ok = wait_while( pin, 0, DHT_PULSE_TIMEOUT_US );
      const unsigned long low_us = micros() - phase_start;

      phase_start = micros();
      const bool high_ok = low_ok && wait_while( pin, 1, DHT_PULSE_TIMEOUT_US );
      const unsigned long high_us_response = micros() - phase_start;

      if( !low_ok || !high_ok )
      {
        reading.last_phase = low_ok ? "response high pulse" : "response low pulse";
        reading.last_pulse_us = low_ok ? high_us_response : low_us;
        result = Result::RESPONSE_TIMEOUT;
      }
    }

    unsigned long min_margin = 0xFFFFFFFFul;

    for( unsigned i = 0; i < 40 && result == Result::OK; i++ )
    {
      phase_start = micros();

      if( !wait_while( pin, 0, DHT_PULSE_TIMEOUT_US ) )
      {
        reading.last_phase = "bit low pulse";
        reading.last_pulse_us = micros() - phase_start;
        reading.last_failed_bit = i;
        reading.last_bits_received = i;
        result = Result::BIT_TIMEOUT;
        break;
      }

      const unsigned long high_start = micros();

      if( !wait_while( pin, 1, DHT_PULSE_TIMEOUT_US ) )
      {
        reading.last_phase = "bit high pulse";
        reading.last_pulse_us = micros() - high_start;
        reading.last_failed_bit = i;
        reading.last_bits_received = i;
        result = Result::BIT_TIMEOUT;
        break;
      }

      const unsigned long high_us = micros() - high_start;

      // how close was this bit to the 0/1 threshold? a small margin means the
      // pulses are smeared (weak pullup, long wire, capacitance)
      const long margin = (long)high_us - (long)DHT_ONE_THRESHOLD_US;
      const unsigned long abs_margin = margin < 0 ? -margin : margin;

      if( abs_margin < min_margin )
      {
        min_margin = abs_margin;
      }

      data[i / 8] <<= 1;

      if( high_us > DHT_ONE_THRESHOLD_US )
      {
        data[i / 8] |= 1;
      }
    }

    if( min_margin != 0xFFFFFFFFul )
    {
      reading.last_min_margin_us = min_margin;
    }
  }

  for( unsigned i = 0; i < 5; i++ )
  {
    reading.last_data[i] = data[i];
  }

  if( result != Result::OK )
  {
    return result;
  }

  const uint8_t checksum = (uint8_t)( ( data[0] + data[1] + data[2] + data[3] ) & 0xFF );

  reading.last_checksum_got = data[4];
  reading.last_checksum_calc = checksum;

  if( data[4] != checksum )
  {
    return Result::CHECKSUM;
  }

  const uint16_t raw_humidity = ( (uint16_t)data[0] << 8 ) | data[1];
  const uint16_t raw_temperature = ( (uint16_t)( data[2] & 0x7F ) << 8 ) | data[3];

  reading.humidity = raw_humidity / 10.0f;
  reading.temp_celsius = raw_temperature / 10.0f;

  if( data[2] & 0x80 )
  {
    reading.temp_celsius = -reading.temp_celsius;
  }

  return Result::OK;
}

unsigned DhtReader::sensor_pin( unsigned sensor ) const
{
  return sensor < sensors.size() ? sensors[sensor].pin : 0;
}

const DhtReader::Reading &DhtReader::reading( unsigned sensor ) const
{
  // out of range returns a default constructed reading instead of reading past
  // the vector
  static const Reading empty;

  return sensor < sensors.size() ? sensors[sensor].reading : empty;
}

bool DhtReader::has_valid_reading() const
{
  for( const SensorState &s : sensors )
  {
    if( s.enabled && s.reading.valid )
    {
      return true;
    }
  }

  return false;
}

/*
 * Only an enabled sensor without a reading is an error: a sensor the operator
 * declared as not present must not paint the LED magenta.
 */
bool DhtReader::sensor_error() const
{
  if( !any_enabled() )
  {
    return false;
  }

  return !has_valid_reading();
}

void DhtReader::set_temp_offset( unsigned sensor, float offset )
{
  if( sensor >= sensors.size() )
  {
    return;
  }

  SensorState &s = sensors[sensor];

  s.temp_offset = offset;

  // the stored value is the corrected one, so it has to be recomputed even
  // when the sensor is not re-read in this cycle
  Reading &r = s.reading;

  if( r.valid && !isnan( r.temp_raw_celsius ) )
  {
    r.temp_celsius = r.temp_raw_celsius + offset;
  }

  LOG.info( String( "sensor " ) + String( sensor ) + " temperature offset " +
            String( offset, 2 ) + " C" );
}

float DhtReader::get_temp_offset( unsigned sensor ) const
{
  return sensor < sensors.size() ? sensors[sensor].temp_offset : 0.0f;
}

bool DhtReader::in_failure_run( unsigned sensor ) const
{
  if( sensor >= sensors.size() )
  {
    return false;
  }

  return sensors[sensor].failures > 0;
}

unsigned long DhtReader::down_for_ms( unsigned sensor ) const
{
  if( !in_failure_run( sensor ) )
  {
    return 0;
  }

  return millis() - sensors[sensor].down_since;
}

unsigned DhtReader::power_cycles_in_run( unsigned sensor ) const
{
  if( !in_failure_run( sensor ) )
  {
    return 0;
  }

  return power_cycles - sensors[sensor].power_cycles_at_run_start;
}

/*
 * Manual power cycle, triggered from the status page. Also the way to verify
 * with a multimeter that the switch really cuts the sensor supply.
 */
void DhtReader::force_power_cycle()
{
  power_cycles++;

  for( SensorState &s : sensors )
  {
    s.failures = 0;
    s.never_answered = 0;
    s.disabled = false;
    s.reprobe_after = 0;
    s.down_since = 0;
    s.reading.valid = false;
  }

  set_power( false );

  state = State::POWER_OFF;
  deadline = millis() + DHT_POWER_OFF_MS;

  LOG.info( String( "manual power cycle, supply off for " ) +
            String( DHT_POWER_OFF_MS ) + " ms" );
}

bool DhtReader::is_enabled( unsigned sensor ) const
{
  if( sensor >= sensors.size() )
  {
    return false;
  }

  return sensors[sensor].enabled;
}

bool DhtReader::any_enabled() const
{
  for( const SensorState &s : sensors )
  {
    if( s.enabled )
    {
      return true;
    }
  }

  return false;
}

/*
 * Enabling or disabling restarts the sensor from a clean state, so a sensor
 * that was just switched on is read in the next cycle without waiting for the
 * disable/re-probe backoff.
 */
void DhtReader::set_enabled( unsigned sensor, bool on )
{
  if( sensor >= sensors.size() )
  {
    return;
  }

  SensorState &s = sensors[sensor];

  if( s.enabled == on )
  {
    return;
  }

  s.enabled = on;

  s.failures = 0;
  s.never_answered = 0;
  s.disabled = false;
  s.reprobe_after = 0;

  s.reading.valid = false;
  s.reading.last_result = Result::NO_RESPONSE;

  LOG.info( String( "sensor " ) + String( sensor ) +
            ( on ? " enabled" : " disabled" ) );

  if( on )
  {
    // read it right away instead of waiting for the current cycle to end
    next_sensor = sensor;
    state = State::READ_NEXT;
  }
}
