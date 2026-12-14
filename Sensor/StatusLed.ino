// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "StatusLed.h"

namespace
{
  constexpr unsigned long BLINK_INTERVAL_MS = 500;
}

void StatusLed::begin()
{
  pinMode( PIN_LED, OUTPUT );
  digitalWrite( PIN_LED, LOW );

  apply( true );
}

bool StatusLed::is_blinking( State state )
{
  switch( state )
  {
    case State::SENSOR_ERROR:
    case State::SERVER_LOST:
    case State::PROVISIONING:
      return true;

    case State::BOOT:
    case State::WIFI_CONNECTING:
    case State::WIFI_CONNECTED:
      return false;
  }

  return false;
}

void StatusLed::set_state( State state_ )
{
  if( state == state_ )
  {
    return;
  }

  state = state_;
  blink_on = true;
  blink_deadline = millis() + BLINK_INTERVAL_MS;

  apply( true );

  Serial.print( "state: " );

  switch( state )
  {
    case State::BOOT:            Serial.println( "boot" ); break;
    case State::WIFI_CONNECTING: Serial.println( "wifi connecting" ); break;
    case State::WIFI_CONNECTED:  Serial.println( "wifi connected" ); break;
    case State::SENSOR_ERROR:    Serial.println( "sensor error" ); break;
    case State::SERVER_LOST:     Serial.println( "server lost" ); break;
    case State::PROVISIONING:    Serial.println( "provisioning ap" ); break;
  }
}

void StatusLed::run()
{
  if( !is_blinking( state ) )
  {
    return;
  }

  const unsigned long now = millis();

  if( now < blink_deadline )
  {
    return;
  }

  blink_deadline = now + BLINK_INTERVAL_MS;
  blink_on = !blink_on;

  apply( blink_on );
}

void StatusLed::apply( bool on )
{
  uint8_t red = 0;
  uint8_t green = 0;
  uint8_t blue = 0;

  if( on )
  {
    switch( state )
    {
      case State::BOOT:            red = 100; green = 100; blue =   0; break;  // yellow
      case State::WIFI_CONNECTING: red = 100; green =   0; blue =   0; break;  // red
      case State::WIFI_CONNECTED:  red =   0; green = 100; blue =   0; break;  // green
      case State::SENSOR_ERROR:    red = 100; green =   0; blue = 100; break;  // magenta
      case State::SERVER_LOST:     red = 100; green =   0; blue =   0; break;  // red
      case State::PROVISIONING:    red =   0; green =  30; blue = 100; break;  // blue
    }
  }

  pixel.setPixelColor( 0, red, green, blue );
  pixel.show();

  digitalWrite( PIN_LED, on ? HIGH : LOW );
}
