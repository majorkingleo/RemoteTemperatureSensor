// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#ifndef DHT_READER_H
#define DHT_READER_H

#include <Arduino.h>

#include <limits>

#include "SensorConfig.h"

/*
 * Reads up to two DHT22 sensors without blocking the main loop.
 *
 * The bit banging is done here instead of with the Adafruit DHT library: that
 * library uses a cycle counter based timeout that is calibrated for AVR and
 * results in several seconds of interrupts()==off on an ESP32 when the sensor
 * does not answer. That trips the ESP32 interrupt watchdog and the board
 * reboots before the first UDP message is sent (see the "interrupt watchdog"
 * reset reason).
 *
 * Every wait below has a microsecond bound, so a missing sensor costs a few
 * hundred microseconds and a half finished transfer a few milliseconds.
 *
 * The DHT22 must not be sampled more often than every 2 s and sometimes locks
 * up completely (see ../pi_sensor). A failed read is retried, and after
 * DHT_FAILURES_BEFORE_RESET failures in a row the sensor power is cycled via
 * PIN_DHT_POWER, which is what recovered the sensor on the Raspberry Pi.
 *
 * A failed read reports where it failed (no response, timeout at bit N,
 * checksum), which tells a wiring problem from a bit timing problem.
 */
class DhtReader
{
public:
  enum class Result : uint8_t
  {
    OK,
    LINE_STUCK_LOW,     // data line is low before the start signal: shorted,
                        // or the sensor has no power
    NO_RESPONSE,        // the sensor never pulled the line low: not connected
    RESPONSE_TIMEOUT,   // the response pulses were too long
    BIT_TIMEOUT,        // the transfer stopped in the middle
    CHECKSUM            // 40 bits received, checksum mismatch
  };

  struct Reading
  {
    // corrected by the configured offset, this is what gets sent and shown
    float temp_celsius = std::numeric_limits<float>::quiet_NaN();
    // what the sensor actually reported, kept for the reference calculation
    float temp_raw_celsius = std::numeric_limits<float>::quiet_NaN();
    float humidity = std::numeric_limits<float>::quiet_NaN();
    bool valid = false;
    unsigned long updated_at = 0;

    Result last_result = Result::NO_RESPONSE;

    // --- diagnostics of the last transaction, filled in by read_raw() -------
    unsigned last_failed_bit = 0;      // bit index the transfer stopped at
    unsigned last_bits_received = 0;   // bits that were decoded before that
    unsigned long last_response_us = 0; // time the sensor needed to answer
    unsigned long last_pulse_us = 0;   // length of the pulse that timed out
    unsigned long last_min_margin_us = 0; // closest bit came this near the
                                          // 0/1 threshold, small = marginal
    const char *last_phase = "";       // which phase failed
    uint8_t last_data[5] = {};
    uint8_t last_checksum_got = 0;
    uint8_t last_checksum_calc = 0;
  };

  // one line description of the last transaction, with the timings
  static String describe( const Reading & reading );

  static const char *result_name( Result result );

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

  Reading readings[MAX_SENSORS];
  float temp_offset[MAX_SENSORS] = {};
  bool enabled[MAX_SENSORS] = {};
  unsigned failures[MAX_SENSORS] = {};
  bool ever_valid[MAX_SENSORS] = {};

  // a sensor that never answered is not retried every cycle: try
  // DHT_NEVER_ANSWERED_READS times, then wait DHT_REPROBE_MS before the next
  // attempt. Without this a sensor that is simply not wired floods the log and
  // the UDP link forever.
  unsigned never_answered[MAX_SENSORS] = {};
  bool disabled[MAX_SENSORS] = {};
  unsigned long reprobe_after[MAX_SENSORS] = {};

  // bookkeeping of the current failure run, to report how long a sensor was
  // gone and whether the power cycle helped
  unsigned long down_since[MAX_SENSORS] = {};
  unsigned power_cycles_at_run_start[MAX_SENSORS] = {};
  bool power_cycle_warning_done[MAX_SENSORS] = {};

  State state = State::SETTLE;
  unsigned next_sensor = 0;
  unsigned long deadline = 0;
  unsigned long cycle_start = 0;
  unsigned power_cycles = 0;

public:
  DhtReader() = default;

  void begin();
  void run();

  // compile time number of sensors (index range), not all of them have to be
  // present: see enabled()
  unsigned sensor_count() const { return SENSOR_COUNT; }
  unsigned sensor_pin( unsigned sensor ) const { return SENSOR_PINS[sensor]; }

  bool is_enabled( unsigned sensor ) const;
  void set_enabled( unsigned sensor, bool enabled );
  bool any_enabled() const;

  // state of the current failure run (0 / false when the sensor is ok)
  bool in_failure_run( unsigned sensor ) const;
  unsigned long down_for_ms( unsigned sensor ) const;
  unsigned power_cycles_in_run( unsigned sensor ) const;

  // switch the sensor power off and on again right now
  void force_power_cycle();

  // added to every reading of that sensor (reference calibration)
  void set_temp_offset( unsigned sensor, float offset );
  float get_temp_offset( unsigned sensor ) const;

  const Reading &reading( unsigned sensor ) const { return readings[sensor]; }

  // true if at least one sensor delivered a valid value
  bool has_valid_reading() const;

  // true if no sensor has a valid reading, used for the error LED
  bool sensor_error() const;

  unsigned get_power_cycles() const { return power_cycles; }

protected:
  void read_sensor( unsigned sensor, unsigned long now );
  void start_power_cycle( unsigned long now );
  void set_power( bool on );

  // one 40 bit transaction, reports where it failed in 'reading'
  static Result read_raw( unsigned pin, Reading &reading );
};

#endif
