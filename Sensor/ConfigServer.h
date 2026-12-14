#ifndef CONFIG_SERVER_H
#define CONFIG_SERVER_H

#include <Arduino.h>
#include <WebServer.h>

#include <optional>

#include "DeviceConfig.h"
#include "DhtReader.h"
#include "SendAction.h"

/*
 * Small admin interface on port 80.
 *
 *   GET /          status page (readings, targets, WLANs) with forms
 *   GET /config    config actions, answers 303 to the status page
 *   GET /status    the same state as JSON, for scripts
 *
 * The config actions are simple GET parameters, so curl/wget can drive them:
 *
 *   /config?SetName=balcony
 *   /config?EnableSensor=0        /config?DisableSensor=1
 *   /config?PowerCycle=1          force a sensor power cycle now
 *   /config?AddTargetIP=192.168.1.10
 *   /config?DelTargetIP=192.168.1.10
 *   /config?AddWlanSsid=MyWiFi&AddWlanPass=secret
 *   /config?AddWlan=MyWiFi%7Csecret        (the '|' separator, url encoded)
 *   /config?DelWlan=MyWiFi
 *
 * This replaces the hand written CommandClient the project was derived from.
 */
class ConfigServer
{
public:
  ConfigServer( DeviceConfig & config_,
                DhtReader & dht_,
                std::optional<SendAction> & send_action_ );

  // only valid while WiFi is connected
  void begin();
  void stop();
  void run();

  void set_reset_reason( const String & reason ) { reset_reason = reason; }

protected:
  WebServer server;

  DeviceConfig & config;
  DhtReader & dht;
  std::optional<SendAction> & send_action;

  String reset_reason;
  bool handlers_registered = false;

  void handle_root();
  void handle_config();
  void handle_status();

  void apply_target_to_sender( const String & ip, bool add );

  String render_page() const;
  String render_state() const;
  String render_json() const;

  static String html_escape( const String & text );
  static bool is_compiled_target( const String & ip );
  String redirect() const;
  String message_page( const String & title, const String & text ) const;

  String add_wlan( const String & ssid, const String & pass );
  String add_target( const String & ip );
  String del_wlan( const String & ssid );
  String del_target( const String & ip );
  String set_name( const String & name );
  String set_sensor( unsigned sensor, bool enabled );

  String badge( const String & text, const char *kind ) const;
  String sensor_controls( unsigned sensor ) const;
};

#endif
