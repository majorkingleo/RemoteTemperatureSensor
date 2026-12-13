#ifndef SEND_ACTION_H
#define SEND_ACTION_H

#include <WiFiUdp.h>
#include <WiFiType.h>
#include <set>

#include "SensorConfig.h"

/*
 * Sends KEY=VALUE;... datagrams to the server.
 *
 * The server list starts with the subnet broadcast address and grows with the
 * IP of every client that talks to the onboard HTTP server (see the
 * RemoteButton project this was derived from).
 */
class SendAction
{
private:
  WiFiUDP Udp;
  const String localIP{};
  const String macAddress{};

  std::set<IPAddress> server_ips{};

  unsigned long count = 0;

public:

  SendAction();

  void add_server_ip( const IPAddress & address );

  // heart beat / generic action, same as the RemoteButton protocol
  void send( const String & action );

  // ACTION=SensorReading;SENSOR=..;TEMP=..;HUM=..;VALID=..
  void send_sensor_reading( unsigned sensor, float temp_celsius, float humidity, bool valid );

  // ACTION=Log;LEVEL=..;MSG=..
  void send_log( const String & level, const String & message );

protected:
  // prefix shared by all messages: TIME, SEQ, MAC, IP, ACTION
  String begin_message( const String & action );

  void send_line( const String & line );
};

#endif
