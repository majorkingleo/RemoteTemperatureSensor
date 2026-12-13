#include "DhtReader.h"

#include "Logger.h"

namespace
{
  /*
   * Waits until the line leaves 'level'. Returns false when the timeout is
   * exceeded. Microseconds only, no cycle counting, so the bound is real.
   */
  inline bool wait_while( unsigned pin, uint8_t level, unsigned long timeout_us )
  {
    const unsigned long start = micros();

    while( digitalRead( pin ) == level )
    {
      if( ( micros() - start ) > timeout_us )
      {
        return false;
      }
    }

    return true;
  }
}

void DhtReader::begin()
{
  pinMode( PIN_DHT_POWER, OUTPUT );
  set_power( true );

  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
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
  float temp_celsius = NAN;
  float humidity = NAN;

  Reading &r = readings[sensor];

  if( !read_raw( SENSOR_PINS[sensor], temp_celsius, humidity ) )
  {
    failures[sensor]++;
    r.valid = false;

    LOG.warn( String( "sensor " ) + String( sensor ) + " read failed (" +
              String( failures[sensor] ) + "/" + String( DHT_FAILURES_BEFORE_RESET ) + ")" );
    return;
  }

  r.temp_celsius = temp_celsius;
  r.humidity = humidity;
  r.valid = true;
  r.updated_at = now;

  failures[sensor] = 0;
  ever_valid[sensor] = true;
}

/*
 * Only power cycles a sensor that worked before. A sensor that never answered
 * since boot is most likely not connected at all - switching its power off and
 * on again does not help, and it would interrupt the working sensor.
 */
void DhtReader::start_power_cycle( unsigned long now )
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( failures[i] < DHT_FAILURES_BEFORE_RESET )
    {
      continue;
    }

    if( !ever_valid[i] )
    {
      LOG.warn( String( "sensor " ) + String( i ) + " never answered, check wiring "
                "and the pullup - not power cycling" );
      failures[i] = 0;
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
 * so 50 us is a safe threshold. The waits are bounded, which keeps the
 * interrupts-off section short even when the sensor stops in the middle of a
 * transfer.
 */
bool DhtReader::read_raw( unsigned pin, float &temp_celsius, float &humidity )
{
  uint8_t data[5] = { 0, 0, 0, 0, 0 };

  // start signal: hold the line low for >= 1 ms, then release it
  pinMode( pin, OUTPUT );
  digitalWrite( pin, LOW );
  delayMicroseconds( DHT_START_LOW_US );
  pinMode( pin, INPUT_PULLUP );

  // the sensor answers with ~80 us low followed by ~80 us high; a missing
  // sensor never pulls the line low and ends here after a few microseconds
  if( !wait_while( pin, HIGH, DHT_RESPONSE_TIMEOUT_US ) ) { return false; }
  if( !wait_while( pin, LOW,  DHT_PULSE_TIMEOUT_US ) )    { return false; }
  if( !wait_while( pin, HIGH, DHT_PULSE_TIMEOUT_US ) )    { return false; }

  bool ok = true;

  noInterrupts();

  for( unsigned i = 0; i < 40 && ok; i++ )
  {
    if( !wait_while( pin, LOW, DHT_PULSE_TIMEOUT_US ) )
    {
      ok = false;
      break;
    }

    const unsigned long high_start = micros();

    if( !wait_while( pin, HIGH, DHT_PULSE_TIMEOUT_US ) )
    {
      ok = false;
      break;
    }

    const unsigned long high_us = micros() - high_start;

    data[i / 8] <<= 1;

    if( high_us > DHT_ONE_THRESHOLD_US )
    {
      data[i / 8] |= 1;
    }
  }

  interrupts();

  if( !ok )
  {
    return false;
  }

  if( data[4] != (uint8_t)( ( data[0] + data[1] + data[2] + data[3] ) & 0xFF ) )
  {
    return false;
  }

  const uint16_t raw_humidity = ( (uint16_t)data[0] << 8 ) | data[1];
  const uint16_t raw_temperature = ( (uint16_t)( data[2] & 0x7F ) << 8 ) | data[3];

  humidity = raw_humidity / 10.0f;
  temp_celsius = raw_temperature / 10.0f;

  if( data[2] & 0x80 )
  {
    temp_celsius = -temp_celsius;
  }

  return true;
}

bool DhtReader::has_valid_reading() const
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( readings[i].valid )
    {
      return true;
    }
  }

  return false;
}

bool DhtReader::sensor_error() const
{
  return !has_valid_reading();
}
