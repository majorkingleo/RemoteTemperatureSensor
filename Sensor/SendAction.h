// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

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
 * IPs configured in secrets.h (SERVER_TARGETS) and with the IP of every client
 * that talks to the onboard HTTP server (RemoteButton behaviour, Phase 3).
 *
 * Every send is verified: a broadcast or a unicast datagram that the network
 * stack refuses is reported on the serial console instead of being silently
 * dropped.
 */
class SendAction
{
private:
  WiFiUDP Udp;
  const String localIP{};
  const String macAddress{};

  std::set<IPAddress> server_ips{};

  String device_name;

  unsigned long count = 0;
  unsigned long failed = 0;
  unsigned long sent_ok = 0;

public:

  SendAction();

  void add_server_ip( const IPAddress & address );

  // name sent as NAME=... in every datagram, sanitized for the protocol
  void set_name( const String & name ) { device_name = name; }
  const String &name() const { return device_name; }
  void remove_server_ip( const IPAddress & address );

  const std::set<IPAddress> & targets() const { return server_ips; }

  unsigned target_count() const { return server_ips.size(); }
  unsigned long failed_count() const { return failed; }
  unsigned long sent_count() const { return sent_ok; }

  // heart beat / generic action, same as the RemoteButton protocol
  bool send( const String & action );

  // ACTION=SensorReading;SENSOR=..;TEMP=..;HUM=..;VALID=..
  bool send_sensor_reading( unsigned sensor, float temp_celsius, float humidity, bool valid );

  // ACTION=Log;LEVEL=..;MSG=..
  bool send_log( const String & level, const String & message );

protected:
  // prefix shared by all messages: TIME, SEQ, MAC, IP, ACTION
  String begin_message( const String & action );

  bool send_line( const String & line );
};

#endif
