// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#ifndef DEVICE_CONFIG_H
#define DEVICE_CONFIG_H

#include <Arduino.h>
#include <Preferences.h>

#include <vector>

#include "SensorConfig.h"

/*
 * Runtime configuration stored in NVS (flash).
 *
 * Only the runtime additions live here: the compile time defaults from
 * secrets.h (WIFI_NETWORKS / SERVER_TARGETS) stay in the firmware and are
 * merged with this list when connecting or sending.
 *
 * NVS keys:
 *   name                       device name, empty = compile time default
 *   sensor_mask                bitmask of the enabled DHT22 sensors
 *   wlan_count, wlan_ssid_<n>, wlan_pass_<n>
 *   target_count, target_ip_<n>
 *   ref_value_<n>, ref_raw_<n>   temperature reference per sensor
 *   pw_hash                      sha256 of the http password, empty = open
 *
 * Preferences only writes when a value actually changes, so the flash wear
 * stays negligible: config changes are rare and readings never touch NVS.
 */
class DeviceConfig
{
public:
  struct Wlan
  {
    String ssid;
    String pass;
  };

  // One entry per sensor, sized to SENSOR_COUNT in begin().
  struct TempReference
  {
    bool set = false;
    float value = 0.0f;   // the temperature the user measured
    float raw = 0.0f;     // what the sensor reported at that moment
  };

  static constexpr unsigned MAX_WLANS = 8;
  static constexpr unsigned MAX_TARGETS = 8;
  static constexpr unsigned SSID_MAX_LENGTH = 32;
  static constexpr unsigned PASS_MAX_LENGTH = 64;

protected:
  Preferences prefs;
  bool available = false;

  std::vector<Wlan> wlans;
  std::vector<String> targets;

  String device_name;
  unsigned sensor_mask = 0;
  bool sensor_mask_set = false;

  std::vector<TempReference> temp_references;

  String password_hash;

public:
  DeviceConfig() = default;

  void begin();

  bool is_available() const { return available; }

  // -------------------------------------------------------------- device name
  // runtime name, empty when the compile time default from secrets.h applies
  const String &name() const { return device_name; }
  void set_name( const String & name );

  // compile time default first, the stored name second, the MAC as last resort
  String effective_name( const String & mac_fallback ) const;

  // ---------------------------------------------------------------- sensors
  // bitmask of the DHT22 sensors that are physically present
  bool sensor_enabled( unsigned index ) const;
  void set_sensor_enabled( unsigned index, bool enabled );

  // --------------------------------------------------- temperature reference
  // A reference value is the real temperature at the sensor when the user sets
  // it. The offset is reference - measured_at_that_moment and is added to every
  // later reading.
  bool has_temp_reference( unsigned index ) const;
  float temp_reference( unsigned index ) const;
  float temp_reference_raw( unsigned index ) const;
  float temp_offset( unsigned index ) const;

  // false when the index is out of range or the value is not plausible
  bool set_temp_reference( unsigned index, float reference, float raw );
  void clear_temp_reference( unsigned index );

  // --------------------------------------------------------------- password
  // sha256 hex of the http password, empty means no authentication
  bool has_password() const { return !password_hash.isEmpty(); }
  const String &password_hash_value() const { return password_hash; }
  void set_password_hash( const String & hash );
  void clear_password();

  unsigned wlan_count() const { return wlans.size(); }
  const Wlan &wlan( unsigned index ) const { return wlans[index]; }
  int find_wlan( const String & ssid ) const;

  // false when the list is full or the ssid is already present
  bool add_wlan( const String & ssid, const String & pass );
  bool remove_wlan( const String & ssid );

  unsigned target_count() const { return targets.size(); }
  const String &target( unsigned index ) const { return targets[index]; }
  int find_target( const String & ip ) const;

  // false when the list is full, the address is invalid or already present
  bool add_target( const String & ip );
  bool remove_target( const String & ip );

  static bool valid_ip( const String & ip );

protected:
  void load();
  void save_wlans();
  void save_targets();
  void save_sensors();
  void save_reference( unsigned index );
};

#endif
