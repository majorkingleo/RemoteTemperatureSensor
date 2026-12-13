/*
 * RemoteTemperatureSensor
 *
 * Reads up to two DHT22 sensors and broadcasts the values as UDP
 * KEY=VALUE;... datagrams to the server. A NeoPixel shows the device state,
 * an optional plain LED mirrors it.
 *
 * Derived from the UselessPope-RemoteButton project; the WiFi handling, the
 * UDP message format and the LED code were reused from there.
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

// Phase 3 (config return path) uses these, kept compiled so the modules stay
// in sync with the RemoteButton origin.
#include "LedCommandSequence.h"
#include "CommandClient.h"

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

Adafruit_NeoPixel neopixel( 1, PIN_NEOPIXEL );
StatusLed status_led( neopixel );
DhtReader dht;

std::optional<MultiWiFi> multi_wifi;
std::optional<SendAction> send_action;

bool wifi_connected = false;
unsigned long next_wifi_attempt = 0;
unsigned long next_send = 0;

/*
 * Connects to the first reachable network from secrets.h. Blocks for the
 * duration of one attempt (a few seconds), which is fine during setup and
 * during the retry window.
 */
bool connect_wifi()
{
  multi_wifi.emplace();

  for( unsigned i = 0; i < SENSOR_MAX_WIFI_NETWORKS && i < sizeof( WIFI_NETWORKS ) / sizeof( WIFI_NETWORKS[0] ); i++ )
  {
    multi_wifi->add( WIFI_NETWORKS[i].ssid, WIFI_NETWORKS[i].pass );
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

void send_pending_readings()
{
  if( !send_action )
  {
    return;
  }

  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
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
    String( "alive uptime=" ) + String( millis() / 1000 ) +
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

  LOG.info( String( "boot, reset reason: " ) + reset_reason_name( esp_reset_reason() ) );

  neopixel.begin();
  status_led.begin();
  status_led.set_state( StatusLed::State::BOOT );

  dht.begin();

  status_led.set_state( StatusLed::State::WIFI_CONNECTING );

  wifi_connected = connect_wifi();

  if( wifi_connected )
  {
    // the constructor caches IP and MAC, so it must be created after connect
    send_action.emplace();

    LOG.set_sink( []( Logger::Level level, const String & message ) {
      if( send_action )
      {
        send_action->send_log( Logger::level_name( level ), message );
      }
    } );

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
      send_action.emplace();

      LOG.set_sink( []( Logger::Level level, const String & message ) {
        if( send_action )
        {
          send_action->send_log( Logger::level_name( level ), message );
        }
      } );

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
    send_action.reset();
    LOG.set_sink( nullptr );
    LOG.error( "wifi connection lost" );
    next_wifi_attempt = now + WIFI_RETRY_INTERVAL_MS;
  }

  dht.run();

  if( wifi_connected && now >= next_send )
  {
    next_send = now + SEND_INTERVAL_MS;
    send_pending_readings();
  }

  update_status_led();
  status_led.run();
}
