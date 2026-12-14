// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#pragma once

#include <Adafruit_NeoPixel.h>

#include "SensorConfig.h"

/*
 * Shows the device state on the NeoPixel and on the optional plain LED.
 *
 * The NeoPixel is updated non blocking: run() has to be called from loop() so
 * a blinking pattern can advance.
 */
class StatusLed
{
public:
  enum class State
  {
    BOOT,
    WIFI_CONNECTING,
    WIFI_CONNECTED,
    SENSOR_ERROR,
    SERVER_LOST,
    PROVISIONING
  };

protected:
  Adafruit_NeoPixel &pixel;
  State state = State::BOOT;

  bool blink_on = false;
  unsigned long blink_deadline = 0;

public:
  StatusLed( Adafruit_NeoPixel &pixel_ )
  : pixel( pixel_ )
  {}

  void begin();
  void set_state( State state_ );
  State get_state() const { return state; }

  void run();

protected:
  static bool is_blinking( State state );

  void apply( bool on );
};
