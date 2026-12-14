// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "DeviceConfig.h"

#include <IPAddress.h>

#include "Logger.h"
#include "secrets.h"

#ifndef SENSOR_SECRETS_VERSION
#error "Sensor/secrets.h is outdated: copy Sensor/secrets.h.example over it"
#endif

#if SENSOR_SECRETS_VERSION < 3
#error "Sensor/secrets.h is outdated (missing SENSOR_NAME): copy Sensor/secrets.h.example over it"
#endif

namespace
{
  constexpr const char *NVS_NAMESPACE = "sensor";

  String wlan_ssid_key( unsigned index ) { return "wlan_ssid_" + String( index ); }
  String ref_value_key( unsigned index ) { return "ref_value_" + String( index ); }
  String ref_raw_key( unsigned index ) { return "ref_raw_" + String( index ); }
  String wlan_pass_key( unsigned index ) { return "wlan_pass_" + String( index ); }
  String target_key( unsigned index ) { return "target_ip_" + String( index ); }
}

void DeviceConfig::begin()
{
  available = prefs.begin( NVS_NAMESPACE, false );

  if( !available )
  {
    LOG.warn( "NVS not available, runtime config is not persisted" );
    return;
  }

  load();

  String sensors;

  for( unsigned i = 0; i < SENSOR_COUNT; i++ )
  {
    sensors += sensor_enabled( i ) ? "1" : "0";
  }

  String offsets;

  for( unsigned i = 0; i < SENSOR_COUNT; i++ )
  {
    if( reference_set[i] )
    {
      offsets += String( " " ) + String( i ) + ":" +
                 String( temp_offset( i ), 2 ) + "C";
    }
  }

  LOG.info( String( "config: name='" ) + effective_name( "?" ) + "', " +
            String( wlan_count() ) + " wlan(s), " + String( target_count() ) +
            " target(s), sensors=" + sensors +
            ( offsets.isEmpty() ? "" : ", offsets" + offsets ) +
            ( has_password() ? ", password set" : "" ) + " from NVS" );
}

void DeviceConfig::load()
{
  wlans.clear();
  targets.clear();

  device_name = prefs.getString( "name", "" );

  for( unsigned i = 0; i < SENSOR_COUNT; i++ )
  {
    reference_set[i] = prefs.isKey( ref_value_key( i ).c_str() ) &&
                       prefs.isKey( ref_raw_key( i ).c_str() );

    if( !reference_set[i] )
    {
      continue;
    }

    reference_value[i] = prefs.getFloat( ref_value_key( i ).c_str(), 0 );
    reference_raw[i] = prefs.getFloat( ref_raw_key( i ).c_str(), 0 );
  }

  password_hash = prefs.getString( "pw_hash", "" );

  const unsigned default_mask = ( 1u << SENSOR_COUNT ) - 1;
  sensor_mask = prefs.getUInt( "sensor_mask", default_mask );
  sensor_mask_set = prefs.isKey( "sensor_mask" );

  const unsigned wlan_total = prefs.getUInt( "wlan_count", 0 );

  for( unsigned i = 0; i < wlan_total && i < MAX_WLANS; i++ )
  {
    Wlan w;
    w.ssid = prefs.getString( wlan_ssid_key( i ).c_str(), "" );
    w.pass = prefs.getString( wlan_pass_key( i ).c_str(), "" );

    if( w.ssid.isEmpty() )
    {
      continue;
    }

    wlans.push_back( w );
  }

  const unsigned target_total = prefs.getUInt( "target_count", 0 );

  for( unsigned i = 0; i < target_total && i < MAX_TARGETS; i++ )
  {
    const String ip = prefs.getString( target_key( i ).c_str(), "" );

    if( ip.isEmpty() )
    {
      continue;
    }

    targets.push_back( ip );
  }
}

void DeviceConfig::save_wlans()
{
  if( !available )
  {
    return;
  }

  prefs.putUInt( "wlan_count", wlan_count() );

  for( unsigned i = 0; i < wlan_count(); i++ )
  {
    prefs.putString( wlan_ssid_key( i ).c_str(), wlans[i].ssid );
    prefs.putString( wlan_pass_key( i ).c_str(), wlans[i].pass );
  }

  // drop the keys of removed entries so the namespace does not grow forever
  for( unsigned i = wlan_count(); i < MAX_WLANS; i++ )
  {
    prefs.remove( wlan_ssid_key( i ).c_str() );
    prefs.remove( wlan_pass_key( i ).c_str() );
  }
}

void DeviceConfig::save_targets()
{
  if( !available )
  {
    return;
  }

  prefs.putUInt( "target_count", target_count() );

  for( unsigned i = 0; i < target_count(); i++ )
  {
    prefs.putString( target_key( i ).c_str(), targets[i] );
  }

  for( unsigned i = target_count(); i < MAX_TARGETS; i++ )
  {
    prefs.remove( target_key( i ).c_str() );
  }
}

void DeviceConfig::set_name( const String & name )
{
  String clean;

  for( unsigned i = 0; i < name.length() && clean.length() < SENSOR_NAME_LENGTH; i++ )
  {
    const char c = name[i];

    // ';' and '=' separate the KEY=VALUE fields of the UDP protocol
    if( c == ';' || c == '=' || c == '\n' || c == '\r' )
    {
      continue;
    }

    clean += c;
  }

  device_name = clean;

  if( available )
  {
    prefs.putString( "name", device_name );
  }
}

String DeviceConfig::effective_name( const String & mac_fallback ) const
{
  if( !device_name.isEmpty() )
  {
    return device_name;
  }

  const String compiled = SENSOR_NAME;

  if( !compiled.isEmpty() )
  {
    return compiled;
  }

  return mac_fallback;
}

bool DeviceConfig::sensor_enabled( unsigned index ) const
{
  if( index >= SENSOR_COUNT )
  {
    return false;
  }

  if( !sensor_mask_set )
  {
    return true;
  }

  return ( sensor_mask & ( 1u << index ) ) != 0;
}

void DeviceConfig::set_sensor_enabled( unsigned index, bool enabled )
{
  if( index >= SENSOR_COUNT )
  {
    return;
  }

  const unsigned bit = 1u << index;

  if( enabled )
  {
    sensor_mask |= bit;
  }
  else
  {
    sensor_mask &= ~bit;
  }

  sensor_mask_set = true;
  save_sensors();
}

void DeviceConfig::save_sensors()
{
  if( !available )
  {
    return;
  }

  prefs.putUInt( "sensor_mask", sensor_mask );
}

bool DeviceConfig::has_temp_reference( unsigned index ) const
{
  return index < SENSOR_COUNT && reference_set[index];
}

float DeviceConfig::temp_reference( unsigned index ) const
{
  return has_temp_reference( index ) ? reference_value[index] : 0.0f;
}

float DeviceConfig::temp_reference_raw( unsigned index ) const
{
  return has_temp_reference( index ) ? reference_raw[index] : 0.0f;
}

float DeviceConfig::temp_offset( unsigned index ) const
{
  if( !has_temp_reference( index ) )
  {
    return 0.0f;
  }

  return reference_value[index] - reference_raw[index];
}

bool DeviceConfig::set_temp_reference( unsigned index, float reference, float raw )
{
  if( index >= SENSOR_COUNT )
  {
    return false;
  }

  // plausible range for a DHT22 plus some headroom
  if( isnan( reference ) || reference < -60.0f || reference > 125.0f )
  {
    return false;
  }

  if( isnan( raw ) || raw < -60.0f || raw > 125.0f )
  {
    return false;
  }

  reference_value[index] = reference;
  reference_raw[index] = raw;
  reference_set[index] = true;

  save_reference( index );
  return true;
}

void DeviceConfig::clear_temp_reference( unsigned index )
{
  if( index >= SENSOR_COUNT )
  {
    return;
  }

  reference_set[index] = false;
  reference_value[index] = 0;
  reference_raw[index] = 0;

  if( available )
  {
    prefs.remove( ref_value_key( index ).c_str() );
    prefs.remove( ref_raw_key( index ).c_str() );
  }
}

void DeviceConfig::save_reference( unsigned index )
{
  if( !available )
  {
    return;
  }

  prefs.putFloat( ref_value_key( index ).c_str(), reference_value[index] );
  prefs.putFloat( ref_raw_key( index ).c_str(), reference_raw[index] );
}

void DeviceConfig::set_password_hash( const String & hash )
{
  password_hash = hash;

  if( available )
  {
    prefs.putString( "pw_hash", password_hash );
  }
}

void DeviceConfig::clear_password()
{
  password_hash = "";

  if( available )
  {
    prefs.remove( "pw_hash" );
  }
}

int DeviceConfig::find_wlan( const String & ssid ) const
{
  for( unsigned i = 0; i < wlans.size(); i++ )
  {
    if( wlans[i].ssid == ssid )
    {
      return (int)i;
    }
  }

  return -1;
}

bool DeviceConfig::add_wlan( const String & ssid, const String & pass )
{
  if( ssid.isEmpty() || ssid.length() > SSID_MAX_LENGTH || pass.length() > PASS_MAX_LENGTH )
  {
    return false;
  }

  if( wlans.size() >= MAX_WLANS || find_wlan( ssid ) >= 0 )
  {
    return false;
  }

  Wlan w;
  w.ssid = ssid;
  w.pass = pass;
  wlans.push_back( w );

  save_wlans();
  return true;
}

bool DeviceConfig::remove_wlan( const String & ssid )
{
  const int index = find_wlan( ssid );

  if( index < 0 )
  {
    return false;
  }

  wlans.erase( wlans.begin() + index );
  save_wlans();
  return true;
}

int DeviceConfig::find_target( const String & ip ) const
{
  for( unsigned i = 0; i < targets.size(); i++ )
  {
    if( targets[i] == ip )
    {
      return (int)i;
    }
  }

  return -1;
}

bool DeviceConfig::valid_ip( const String & ip )
{
  IPAddress address;
  return address.fromString( ip ) != 0;
}

bool DeviceConfig::add_target( const String & ip )
{
  if( !valid_ip( ip ) )
  {
    return false;
  }

  if( targets.size() >= MAX_TARGETS || find_target( ip ) >= 0 )
  {
    return false;
  }

  targets.push_back( ip );

  save_targets();
  return true;
}

bool DeviceConfig::remove_target( const String & ip )
{
  const int index = find_target( ip );

  if( index < 0 )
  {
    return false;
  }

  targets.erase( targets.begin() + index );
  save_targets();
  return true;
}
