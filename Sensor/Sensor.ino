// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

/*
 * RemoteTemperatureSensor
 *
 * Reads up to two DHT22 sensors and broadcasts the values as UDP
 * KEY=VALUE;... datagrams to the server. A NeoPixel shows the device state,
 * an optional plain LED mirrors it. A small HTTP server on port 80 shows the
 * state and accepts additional UDP targets and WLAN credentials, which are
 * persisted in NVS.
 *
 * Derived from the UselessPope-RemoteButton project; the WiFi handling, the
 * UDP message format and the message layout were reused from there.
 *
 * See docs/plan.md, docs/pinning.md and docs/implementation-plan-low-cost-agent.md
 */

#include <WiFi.h>
#include <esp_system.h>
#include <Adafruit_NeoPixel.h>
#include <optional>
#include <vector>

#include "SensorConfig.h"
#include "secrets.h"

#include "Logger.h"
#include "DhtReader.h"
#include "StatusLed.h"
#include "SendAction.h"
#include "MultiWiFi.h"
#include "DeviceConfig.h"
#include "ConfigServer.h"

namespace {

  constexpr unsigned long WIFI_RETRY_INTERVAL_MS = 30000;

  const char * reset_reason_name( esp_reset_reason_t reason )
  {
    switch( reason ) {
      case ESP_RST_POWERON:   return "power-on";
      case ESP_RST_EXT:       return "external reset pin";
      case ESP_RST_SW:        return "software restart";
      case ESP_RST_PANIC:     return "panic/exception";
      case ESP_RST_INT_WDT:   return "interrupt watchdog";
      case ESP_RST_TASK_WDT:  return "task watchdog";
      case ESP_RST_WDT:       return "other watchdog";
      case ESP_RST_DEEPSLEEP: return "deep sleep wake up";
      case ESP_RST_BROWNOUT:  return "brownout";
      case ESP_RST_SDIO:      return "sdio";
      default:                return "unknown";
    }
  }
}

namespace {

  // debounce state of the BOOT button
  int           boot_button_raw = HIGH;
  unsigned long boot_button_raw_changed = 0;
  bool          boot_button_pressed = false;

  void poll_boot_button( unsigned long now )
  {
    const int raw = digitalRead( PIN_BUTTON_BOOT );

    if( raw != boot_button_raw )
    {
      boot_button_raw = raw;
      boot_button_raw_changed = now;
      return;
    }

    if( ( now - boot_button_raw_changed ) < BUTTON_DEBOUNCE_MS )
    {
      return;
    }

    const bool pressed = ( raw == LOW );

    if( pressed == boot_button_pressed )
    {
      return;
    }

    boot_button_pressed = pressed;

    LOG.info( pressed ? "boot button pressed" : "boot button released" );
  }
}

Adafruit_NeoPixel neopixel( 1, PIN_NEOPIXEL );
StatusLed status_led( neopixel );
DhtReader dht;
DeviceConfig device_config;

std::optional<MultiWiFi> multi_wifi;
std::optional<SendAction> send_action;

ConfigServer config_server( device_config, dht, send_action );

bool wifi_connected = false;
unsigned long next_wifi_attempt = 0;
unsigned long next_send = 0;

/*
 * Connects to the first reachable network. The compile time networks from
 * secrets.h are tried in order, then the runtime ones added over HTTP.
 * Blocks for the duration of one attempt, which is fine during setup and in
 * the retry window.
 */
bool connect_wifi()
{
  multi_wifi.emplace();

  for( const auto & network : WIFI_NETWORKS )
  {
    multi_wifi->add( network.ssid, network.pass );
  }

  for( unsigned i = 0; i < device_config.wlan_count(); i++ )
  {
    multi_wifi->add( device_config.wlan( i ).ssid.c_str(),
                     device_config.wlan( i ).pass.c_str() );
  }

  WiFi.mode( WIFI_STA );

  const int status = multi_wifi->run();

  if( status != WL_CONNECTED )
  {
    return false;
  }

  Serial.print( "wifi: " ); Serial.println( WiFi.localIP().toString() );
  Serial.print( "mac:  " ); Serial.println( WiFi.macAddress() );

  return true;
}

/*
 * The constructor caches IP and MAC, so this must run after connecting, and
 * has to be re-run after a reconnect.
 */
void start_send_action()
{
  send_action.emplace();
  send_action->set_name( device_config.effective_name( WiFi.macAddress() ) );

  for( unsigned i = 0; i < device_config.target_count(); i++ )
  {
    IPAddress ip;

    if( ip.fromString( device_config.target( i ) ) )
    {
      send_action->add_server_ip( ip );
    }
  }

  for( const auto & ip : send_action->targets() )
  {
    Serial.print( "  target " );
    Serial.print( ip.toString() );
    Serial.print( ":" );
    Serial.println( UDP_PORT );
  }

  LOG.set_sink( []( Logger::Level level, const String & message ) {
    if( send_action )
    {
      send_action->send_log( Logger::level_name( level ), message );
    }
  } );
}

void stop_send_action()
{
  LOG.set_sink( nullptr );
  send_action.reset();
}

void send_pending_readings()
{
  if( !send_action )
  {
    return;
  }

  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
    if( !dht.is_enabled( i ) )
    {
      continue;
    }

    const DhtReader::Reading &r = dht.reading( i );

    // an invalid reading is reported as a Log warning by the DhtReader, there
    // is nothing to store for the server
    if( !r.valid )
    {
      continue;
    }

    const bool ok = send_action->send_sensor_reading( i, r.temp_celsius, r.humidity, r.valid );

    LOG.debug( String( "sent reading sensor=" ) + String( i ) +
               " temp=" + String( r.temp_celsius, 2 ) +
               " hum=" + String( r.humidity, 2 ) +
               ( ok ? "" : " FAILED" ) );
  }

  if( !SEND_HEARTBEAT )
  {
    return;
  }

  const String heartbeat =
    String( "alive name=" ) + send_action->name() +
    " fw=" + String( FW_VERSION ) +
    " uptime=" + String( millis() / 1000 ) +
    " rssi=" + String( WiFi.RSSI() ) +
    " targets=" + String( send_action->target_count() ) +
    " power_cycles=" + String( dht.get_power_cycles() ) +
    " sent=" + String( send_action->sent_count() ) +
    " failed=" + String( send_action->failed_count() );

  const bool ok = send_action->send_log( "INFO", heartbeat );

  // DEBUG stays on the serial console only, so this cannot recurse into the
  // UDP sink that produced it
  LOG.debug( String( "sent log: " ) + heartbeat + ( ok ? "" : " FAILED" ) );
}

void update_status_led()
{
  if( !wifi_connected )
  {
    status_led.set_state( StatusLed::State::WIFI_CONNECTING );
    return;
  }

  if( dht.sensor_error() )
  {
    status_led.set_state( StatusLed::State::SENSOR_ERROR );
    return;
  }

  status_led.set_state( StatusLed::State::WIFI_CONNECTED );
}

void setup()
{
  Serial.begin( SERIAL_BAUD );
  delay( 200 );

  const String reset_reason = reset_reason_name( esp_reset_reason() );

  LOG.info( String( "boot, reset reason: " ) + reset_reason );

  // GPIO0 is a strapping pin: plain input with pullup, never driven
  pinMode( PIN_BUTTON_BOOT, INPUT_PULLUP );
  boot_button_raw = digitalRead( PIN_BUTTON_BOOT );
  boot_button_raw_changed = millis();

  neopixel.begin();
  status_led.begin();
  status_led.set_state( StatusLed::State::BOOT );

  dht.begin();

  // runtime config has to be loaded before connecting: it may contain the only
  // reachable network
  device_config.begin();

  // a sensor the operator declared as not present is not read at all
  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
    dht.set_enabled( i, device_config.sensor_enabled( i ) );

    // calibration from a reference measurement survives a reboot
    if( device_config.has_temp_reference( i ) )
    {
      dht.set_temp_offset( i, device_config.temp_offset( i ) );
    }
  }

  status_led.set_state( StatusLed::State::WIFI_CONNECTING );

  wifi_connected = connect_wifi();

  if( wifi_connected )
  {
    start_send_action();

    config_server.set_reset_reason( reset_reason );
    config_server.begin();

    LOG.info( "server targets ready" );

    // send the first message right away: waiting a full interval makes a
    // broken target list look like a reboot loop before the first datagram
    next_send = millis();

    status_led.set_state( StatusLed::State::WIFI_CONNECTED );
  }
  else
  {
    LOG.warn( "wifi connect failed, retrying" );
    next_wifi_attempt = millis() + WIFI_RETRY_INTERVAL_MS;
  }
}

void loop()
{
  const unsigned long now = millis();

  if( !wifi_connected && now >= next_wifi_attempt )
  {
    wifi_connected = connect_wifi();

    if( wifi_connected )
    {
      start_send_action();
      config_server.begin();

      LOG.info( "wifi connected after retry" );
      next_send = now;
    }
    else
    {
      next_wifi_attempt = now + WIFI_RETRY_INTERVAL_MS;
    }
  }

  if( wifi_connected && WiFi.status() != WL_CONNECTED )
  {
    wifi_connected = false;

    config_server.stop();
    stop_send_action();

    LOG.error( "wifi connection lost" );
    next_wifi_attempt = now + WIFI_RETRY_INTERVAL_MS;
  }

  poll_boot_button( now );

  dht.run();

  if( wifi_connected && now >= next_send )
  {
    next_send = now + SEND_INTERVAL_MS;
    send_pending_readings();
  }

  if( wifi_connected )
  {
    config_server.run();
  }

  update_status_led();
  status_led.run();
}
