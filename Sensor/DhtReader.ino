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

void DhtReader::begin()
{
  pinMode( PIN_DHT_POWER, OUTPUT );
  set_power( true );

  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    enabled[i] = true;
    pinMode( SENSOR_PINS[i], INPUT_PULLUP );

    LOG.info( String( "DHT22 " ) + String( i ) + " on GPIO" + String( SENSOR_PINS[i] ) );
  }

  LOG.info( String( "DHT22 sensors configured: " ) + String( SENSOR_COUNT ) );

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
      while( next_sensor < SENSOR_COUNT && next_sensor < MAX_SENSORS && !enabled[next_sensor] )
      {
        next_sensor++;
      }

      if( next_sensor >= SENSOR_COUNT || next_sensor >= MAX_SENSORS )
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
      for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
      {
        failures[i] = 0;
      }

      state = State::SETTLE;
      deadline = now + DHT_POWER_ON_SETTLE_MS;
      return;
  }
}

void DhtReader::read_sensor( unsigned sensor, unsigned long now )
{
  Reading &r = readings[sensor];

  if( disabled[sensor] )
  {
    if( now < reprobe_after[sensor] )
    {
      return;
    }

    // re-probe window: give the sensor another chance
    disabled[sensor] = false;
    never_answered[sensor] = 0;

    LOG.info( String( "sensor " ) + String( sensor ) + " re-probing" );
  }

  r.last_result = read_raw( SENSOR_PINS[sensor], r );

  if( r.last_result != Result::OK )
  {
    failures[sensor]++;
    r.valid = false;

    if( !ever_valid[sensor] )
    {
      never_answered[sensor]++;
    }

    String detail = result_name( r.last_result );

    if( r.last_result == Result::BIT_TIMEOUT )
    {
      detail += " at bit " + String( r.last_failed_bit );
    }
    else if( r.last_result == Result::CHECKSUM )
    {
      detail += String( " got 0x" ) + String( r.last_checksum_got, HEX ) +
                " expected 0x" + String( r.last_checksum_calc, HEX );
    }

    // only the first failure of a run and the one that triggers the power
    // cycle go out as a warning, the ones in between stay on the console
    if( failures[sensor] == 1 || failures[sensor] >= DHT_FAILURES_BEFORE_RESET )
    {
      LOG.warn( String( "sensor " ) + String( sensor ) + " read failed (" +
                String( failures[sensor] ) + "/" + String( DHT_FAILURES_BEFORE_RESET ) +
                "): " + detail );
    }
    else
    {
      LOG.debug( String( "sensor " ) + String( sensor ) + " read failed (" +
                 String( failures[sensor] ) + "): " + detail );
    }

    if( !ever_valid[sensor] && never_answered[sensor] >= DHT_NEVER_ANSWERED_READS )
    {
      disabled[sensor] = true;
      reprobe_after[sensor] = now + DHT_REPROBE_MS;

      LOG.warn( String( "sensor " ) + String( sensor ) + " never answered, disabling it; "
                "check wiring and the pullup. next try in " +
                String( DHT_REPROBE_MS / 1000 ) + " s" );
    }

    return;
  }

  if( disabled[sensor] || never_answered[sensor] > 0 )
  {
    LOG.info( String( "sensor " ) + String( sensor ) + " is answering again" );
  }

  r.valid = true;
  r.updated_at = now;

  failures[sensor] = 0;
  never_answered[sensor] = 0;
  ever_valid[sensor] = true;
}

/*
 * Only power cycles a sensor that worked before. A sensor that never answered
 * is handled by the disable/re-probe logic in read_sensor().
 */
void DhtReader::start_power_cycle( unsigned long now )
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( !enabled[i] || disabled[i] || failures[i] < DHT_FAILURES_BEFORE_RESET || !ever_valid[i] )
    {
      continue;
    }

    LOG.warn( String( "sensor " ) + String( i ) + " keeps failing, power cycling" );

    power_cycles++;
    set_power( false );

    state = State::POWER_OFF;
    deadline = now + DHT_POWER_OFF_MS;
    return;
  }

  // everything ok, start the next cycle
  cycle_start = now;
  next_sensor = 0;
  state = State::READ_NEXT;
}

void DhtReader::set_power( bool on )
{
  digitalWrite( PIN_DHT_POWER, on ? HIGH : LOW );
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
    if( !wait_while( pin, 1, DHT_RESPONSE_TIMEOUT_US ) )
    {
      result = Result::NO_RESPONSE;
    }
    else if( !wait_while( pin, 0, DHT_PULSE_TIMEOUT_US ) ||
             !wait_while( pin, 1, DHT_PULSE_TIMEOUT_US ) )
    {
      result = Result::RESPONSE_TIMEOUT;
    }

    for( unsigned i = 0; i < 40 && result == Result::OK; i++ )
    {
      if( !wait_while( pin, 0, DHT_PULSE_TIMEOUT_US ) )
      {
        result = Result::BIT_TIMEOUT;
        reading.last_failed_bit = i;
        break;
      }

      const unsigned long high_start = micros();

      if( !wait_while( pin, 1, DHT_PULSE_TIMEOUT_US ) )
      {
        result = Result::BIT_TIMEOUT;
        reading.last_failed_bit = i;
        break;
      }

      const unsigned long high_us = micros() - high_start;

      data[i / 8] <<= 1;

      if( high_us > DHT_ONE_THRESHOLD_US )
      {
        data[i / 8] |= 1;
      }
    }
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

bool DhtReader::has_valid_reading() const
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( enabled[i] && readings[i].valid )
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

bool DhtReader::is_enabled( unsigned sensor ) const
{
  if( sensor >= SENSOR_COUNT || sensor >= MAX_SENSORS )
  {
    return false;
  }

  return enabled[sensor];
}

bool DhtReader::any_enabled() const
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( enabled[i] )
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
  if( sensor >= SENSOR_COUNT || sensor >= MAX_SENSORS )
  {
    return;
  }

  if( enabled[sensor] == on )
  {
    return;
  }

  enabled[sensor] = on;

  failures[sensor] = 0;
  never_answered[sensor] = 0;
  disabled[sensor] = false;
  reprobe_after[sensor] = 0;

  readings[sensor].valid = false;
  readings[sensor].last_result = Result::NO_RESPONSE;

  LOG.info( String( "sensor " ) + String( sensor ) +
            ( on ? " enabled" : " disabled" ) );

  if( on )
  {
    // read it right away instead of waiting for the current cycle to end
    next_sensor = sensor;
    state = State::READ_NEXT;
  }
}
