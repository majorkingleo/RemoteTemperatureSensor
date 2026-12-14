// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "SendAction.h"

#include <WiFi.h>

#include "secrets.h"

#ifndef SENSOR_SECRETS_VERSION
#error "Sensor/secrets.h is outdated: copy Sensor/secrets.h.example over it"
#endif

#if SENSOR_SECRETS_VERSION < 2
#error "Sensor/secrets.h is outdated (missing SERVER_TARGETS): copy Sensor/secrets.h.example over it"
#endif

void SendAction::add_server_ip( const IPAddress & address )
{
  server_ips.insert( address );
}

void SendAction::remove_server_ip( const IPAddress & address )
{
  server_ips.erase( address );
}

SendAction::SendAction()
: localIP( WiFi.localIP().toString() ),
  macAddress( WiFi.macAddress() )
{
  // a bound socket makes the local port deterministic and allows receiving
  // (the ACK used by the server detection in Phase 3)
  Udp.begin( 0 );

  const uint32_t local_ip = WiFi.localIP();
  const uint32_t broadcast_ip = local_ip | ( ~ (uint32_t)WiFi.subnetMask() );

  add_server_ip( IPAddress{ broadcast_ip } );

  for( const char *target : SERVER_TARGETS )
  {
    IPAddress ip;

    if( !ip.fromString( target ) )
    {
      Serial.print( "invalid SERVER_TARGETS entry: " );
      Serial.println( target );
      continue;
    }

    add_server_ip( ip );
  }

  Serial.print( "broadcast: " );
  Serial.println( IPAddress{ broadcast_ip }.toString() );

  Serial.print( "udp targets (" );
  Serial.print( (unsigned)server_ips.size() );
  Serial.println( "):" );

  for( const auto & ip : server_ips )
  {
    Serial.print( "  " );
    Serial.print( ip.toString() );
    Serial.print( ":" );
    Serial.println( UDP_PORT );
  }
}

/*
 * TIME is the uptime in milliseconds, the server timestamps on receipt.
 * SEQ makes duplicated datagrams identifiable.
 */
String SendAction::begin_message( const String & action )
{
  String message;

  message += "TIME=" + String( millis() );
  message += ";SEQ=" + String( count++ );
  message += ";NAME=" + ( device_name.isEmpty() ? macAddress : device_name );
  message += ";MAC=" + macAddress;
  message += ";IP=" + localIP;
  message += ";ACTION=" + action;

  return message;
}

bool SendAction::send( const String & action )
{
  return send_line( begin_message( action ) );
}

bool SendAction::send_sensor_reading( unsigned sensor, float temp_celsius, float humidity, bool valid )
{
  String message = begin_message( "SensorReading" );

  message += ";SENSOR=" + String( sensor );
  message += ";TEMP=" + String( temp_celsius, 2 );
  message += ";HUM=" + String( humidity, 2 );
  message += ";VALID=" + String( valid ? 1 : 0 );

  return send_line( message );
}

bool SendAction::send_log( const String & level, const String & message_text )
{
  String message = begin_message( "Log" );

  message += ";LEVEL=" + level;
  message += ";MSG=" + message_text;

  return send_line( message );
}

/*
 * The trailing newline keeps the format identical to the RemoteButton, whose
 * server side splits the datagram into lines first.
 *
 * Serial is used for the error report instead of LOG: the Logger forwards to
 * this very function, so logging here would recurse.
 */
bool SendAction::send_line( const String & line )
{
  const String msg_data = line + "\n";

  bool ok = true;

  for( const auto & ip : server_ips )
  {
    if( Udp.beginPacket( ip, UDP_PORT ) != 1 )
    {
      Serial.print( "beginPacket failed for " );
      Serial.println( ip.toString() );
      ok = false;
      continue;
    }

    Udp.write( reinterpret_cast<const uint8_t*>( msg_data.c_str() ), msg_data.length() );

    if( Udp.endPacket() != 1 )
    {
      Serial.print( "endPacket failed for " );
      Serial.println( ip.toString() );
      ok = false;
    }
  }

  if( ok )
  {
    sent_ok++;
  }
  else
  {
    failed++;
  }

  return ok;
}
