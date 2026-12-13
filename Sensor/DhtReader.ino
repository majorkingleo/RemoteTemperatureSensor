#include "DhtReader.h"

#include "Logger.h"

void DhtReader::begin()
{
  pinMode( PIN_DHT_POWER, OUTPUT );
  set_power( true );

  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    sensors[i] = new DHT( SENSOR_PINS[i], DHT22 );
    sensors[i]->begin();
  }

  LOG.info( String( "DHT22 sensors configured: " ) + String( SENSOR_COUNT ) );

  const unsigned long now = millis();
  state = State::SETTLE;
  deadline = now + DHT_POWER_ON_SETTLE_MS;
}

/*
 * Non blocking state machine. The DHT read itself blocks for a few
 * milliseconds, everything around it is deadline based.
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
  // the first call performs the 40 bit transaction, the second one returns the
  // cached value of the same read
  const float humidity = sensors[sensor]->readHumidity( true );
  const float temp_celsius = sensors[sensor]->readTemperature( false, false );

  Reading &r = readings[sensor];

  if( isnan( humidity ) || isnan( temp_celsius ) )
  {
    failures[sensor]++;
    r.valid = false;

    LOG.warn( String( "sensor " ) + String( sensor ) + " read failed (" +
              String( failures[sensor] ) + "/" + String( DHT_FAILURES_BEFORE_RESET ) + ")" );
    return;
  }

  // readHumidity()/readTemperature() share one 40 bit transaction, the second
  // call returns the cached value of the same read.
  r.temp_celsius = temp_celsius;
  r.humidity = humidity;
  r.valid = true;
  r.updated_at = now;
  failures[sensor] = 0;
}

/*
 * Only power cycles when a sensor really failed. A cycle with good values just
 * waits for the next sample interval.
 */
void DhtReader::start_power_cycle( unsigned long now )
{
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( failures[i] < DHT_FAILURES_BEFORE_RESET )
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
  for( unsigned i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++ )
  {
    if( !readings[i].valid )
    {
      return true;
    }
  }

  return false;
}
