#include "SendAction.h"

#include <WiFi.h>

SendAction::SendAction()
: localIP( WiFi.localIP().toString() ),
  macAddress( WiFi.macAddress() )
{
  uint32_t local_ip = WiFi.localIP();
  uint32_t broadcast_ip = local_ip | ( ~ (uint32_t)WiFi.subnetMask() );

  Serial.write( "Broadcastip=" );
  Serial.write( IPAddress{ broadcast_ip }.toString().c_str() );
  Serial.write( "\n" );

  add_server_ip( IPAddress{ broadcast_ip } );
}

void SendAction::add_server_ip( const IPAddress & address )
{
  server_ips.insert( address );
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
  message += ";MAC=" + macAddress;
  message += ";IP=" + localIP;
  message += ";ACTION=" + action;

  return message;
}

void SendAction::send( const String & action )
{
  send_line( begin_message( action ) );
}

void SendAction::send_sensor_reading( unsigned sensor, float temp_celsius, float humidity, bool valid )
{
  String message = begin_message( "SensorReading" );

  message += ";SENSOR=" + String( sensor );
  message += ";TEMP=" + String( temp_celsius, 2 );
  message += ";HUM=" + String( humidity, 2 );
  message += ";VALID=" + String( valid ? 1 : 0 );

  send_line( message );
}

void SendAction::send_log( const String & level, const String & message_text )
{
  String message = begin_message( "Log" );

  message += ";LEVEL=" + level;
  message += ";MSG=" + message_text;

  send_line( message );
}

/*
 * The trailing newline keeps the format identical to the RemoteButton, whose
 * server side splits the datagram into lines first.
 */
void SendAction::send_line( const String & line )
{
  const String msg_data = line + "\n";

  for( const auto & ip : server_ips )
  {
    Udp.beginPacket( ip, UDP_PORT );
    Udp.write( reinterpret_cast<const uint8_t*>( msg_data.c_str() ), msg_data.length() );
    Udp.endPacket();
  }
}
