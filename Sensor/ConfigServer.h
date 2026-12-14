// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#pragma once

#include <Arduino.h>
#include <WebServer.h>

#include <optional>

#include "DeviceConfig.h"
#include "DhtReader.h"
#include "SendAction.h"
#include "SensorConfig.h"

/*
 * Small admin interface on port 80.
 *
 *   GET  /          status page (readings, targets, WLANs) with forms
 *   GET  /config    config actions, answers 303 to the status page
 *   GET  /status    the same state as JSON, for scripts
 *   POST /update    firmware upload (OTA), only with password + maintenance
 *
 * The config actions are simple GET parameters, so curl/wget can drive them:
 *
 *   /config?Maintenance=1        enable the config buttons (auto off after 10 min)
 *   /config?SetRef=0&RefValue=21.5  temperature reference for sensor 0
 *   /config?ClearRef=0
 *   /config?SetPassword=<pw>        require http basic auth from now on
 *   /config?ClearPassword=1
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

  // provisioning access point: local_ip() reports the softAP address, the page
  // shows a banner and a successfully added WLAN reboots the device
  void set_ap_mode( bool on, const String & ssid = "" );

protected:
  WebServer server;

  DeviceConfig & config;
  DhtReader & dht;
  std::optional<SendAction> & send_action;

  String reset_reason;
  bool handlers_registered = false;

  // OTA state, shared between the upload callback and the completion handler
  bool ota_started = false;
  bool ota_failed = false;

  // true while the device runs as provisioning access point
  bool ap_mode = false;
  String ap_ssid;

  // config changes are only accepted while maintenance mode is on, so a stray
  // click cannot change anything
  unsigned long maintenance_until = 0;

  void handle_root();
  void handle_config();
  void handle_status();
  void handle_update_upload();
  void handle_update_done();

  // not const: they read the request headers through WebServer
  bool ota_permitted();
  bool auth_valid();

  void apply_target_to_sender( const String & ip, bool add );

  String render_page() const;
  String render_state() const;
  String render_json() const;

  static String html_escape( const String & text );
  static bool is_compiled_target( const String & ip );
  IPAddress local_ip() const;
  String redirect() const;
  String message_page( const String & title, const String & text ) const;

  String add_wlan( const String & ssid, const String & pass );
  String add_target( const String & ip );
  String del_wlan( const String & ssid );
  String del_target( const String & ip );
  String set_name( const String & name );
  String set_sensor( unsigned sensor, bool enabled );
  String set_reference( unsigned sensor, const String & value );
  String clear_reference( unsigned sensor );
  String set_password( const String & password );
  String clear_password();

  bool maintenance_active() const;
  String maintenance_left() const;
  const char *disabled() const;

  bool check_auth();
  void request_auth();

  String badge( const String & text, const char *kind ) const;
  String sensor_controls( unsigned sensor ) const;
};
