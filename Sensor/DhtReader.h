#ifndef DHT_READER_H
#define DHT_READER_H

#include <Arduino.h>
#include <DHT.h>

#include <limits>

#include "SensorConfig.h"

/*
 * Reads up to two DHT22 sensors without blocking the main loop.
 *
 * The DHT22 must not be sampled more often than every 2 s and sometimes locks
 * up completely (see ../pi_sensor). A failed read is retried, and after
 * DHT_FAILURES_BEFORE_RESET failures in a row the sensor power is cycled via
 * PIN_DHT_POWER, which is what recovered the sensor on the Raspberry Pi.
 *
 * Usage: begin() once in setup(), run() from every loop() iteration.
 */
class DhtReader
{
public:
  struct Reading
  {
    float temp_celsius = std::numeric_limits<float>::quiet_NaN();
    float humidity = std::numeric_limits<float>::quiet_NaN();
    bool valid = false;
    unsigned long updated_at = 0;
  };

protected:
  static constexpr unsigned MAX_SENSORS = 2;
  static constexpr unsigned SENSOR_PINS[MAX_SENSORS] = { PIN_DHT22_0, PIN_DHT22_1 };

  enum class State
  {
    SETTLE,       // waiting for the sensor after power on
    READ_NEXT,    // read the next sensor in this cycle
    GAP,          // wait between two sensors
    CYCLE_WAIT,   // wait for the next sample interval
    POWER_OFF,    // sensor power is switched off
  };

  DHT *sensors[MAX_SENSORS] = {};

  Reading readings[MAX_SENSORS];
  unsigned failures[MAX_SENSORS] = {};

  State state = State::SETTLE;
  unsigned next_sensor = 0;
  unsigned long deadline = 0;
  unsigned long cycle_start = 0;
  unsigned power_cycles = 0;

public:
  DhtReader() = default;

  void begin();
  void run();

  unsigned sensor_count() const { return SENSOR_COUNT; }

  const Reading &reading( unsigned sensor ) const { return readings[sensor]; }

  // true if at least one sensor delivered a valid value in the last cycle
  bool has_valid_reading() const;

  // true if a sensor failed and the error state should be shown
  bool sensor_error() const;

  unsigned get_power_cycles() const { return power_cycles; }

protected:
  void read_sensor( unsigned sensor, unsigned long now );
  void start_power_cycle( unsigned long now );
  void set_power( bool on );
};

#endif
