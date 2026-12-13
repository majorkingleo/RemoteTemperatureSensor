#ifndef DEVICE_CONFIG_H
#define DEVICE_CONFIG_H

#include <Arduino.h>
#include <Preferences.h>

#include <vector>

/*
 * Runtime configuration stored in NVS (flash).
 *
 * Only the runtime additions live here: the compile time defaults from
 * secrets.h (WIFI_NETWORKS / SERVER_TARGETS) stay in the firmware and are
 * merged with this list when connecting or sending.
 *
 * NVS keys:
 *   wlan_count, wlan_ssid_<n>, wlan_pass_<n>
 *   target_count, target_ip_<n>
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

  static constexpr unsigned MAX_WLANS = 8;
  static constexpr unsigned MAX_TARGETS = 8;
  static constexpr unsigned SSID_MAX_LENGTH = 32;
  static constexpr unsigned PASS_MAX_LENGTH = 64;

protected:
  Preferences prefs;
  bool available = false;

  std::vector<Wlan> wlans;
  std::vector<String> targets;

public:
  DeviceConfig() = default;

  void begin();

  bool is_available() const { return available; }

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
};

#endif
