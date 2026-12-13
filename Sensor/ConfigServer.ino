#include "ConfigServer.h"

#include <WiFi.h>

#include "Logger.h"
#include "SensorConfig.h"
#include "secrets.h"

namespace
{
  constexpr const char *STYLE =
    "<style>"
    "body{font-family:monospace;margin:1.5em;max-width:52em}"
    "h1{font-size:1.3em}h2{font-size:1.05em;margin-bottom:.3em}"
    "table{border-collapse:collapse}td,th{padding:.15em .8em .15em 0;text-align:left}"
    ".muted{color:#666}.warn{color:#b00}"
    "form{margin:.3em 0}input{padding:.15em}"
    "</style>";

  // networks and targets from secrets.h cannot be removed at runtime
  constexpr bool COMPILED_IN = true;
}

ConfigServer::ConfigServer( DeviceConfig & config_,
                            DhtReader & dht_,
                            std::optional<SendAction> & send_action_ )
: server( WEB_SERVER_PORT ),
  config( config_ ),
  dht( dht_ ),
  send_action( send_action_ )
{
}

bool ConfigServer::is_compiled_target( const String & ip )
{
  for( const char *compiled : SERVER_TARGETS )
  {
    if( ip == compiled )
    {
      return true;
    }
  }

  return false;
}

void ConfigServer::begin()
{
  // begin() only rebinds the socket after a reconnect, registering the
  // handlers again would append duplicates to the WebServer handler list
  if( !handlers_registered )
  {
    server.on( "/", HTTP_GET, [this]() { handle_root(); } );
    server.on( "/config", HTTP_GET, [this]() { handle_config(); } );
    server.on( "/status", HTTP_GET, [this]() { handle_status(); } );
    server.onNotFound( [this]() { server.send( 404, "text/plain", "not found" ); } );

    handlers_registered = true;
  }

  server.begin();

  LOG.info( String( "http config on port " ) + String( WEB_SERVER_PORT ) + " http://" +
            WiFi.localIP().toString() + "/" );
}

void ConfigServer::stop()
{
  server.stop();
}

void ConfigServer::run()
{
  server.handleClient();
}

void ConfigServer::handle_root()
{
  server.send( 200, "text/html", render_page() );
}

void ConfigServer::handle_status()
{
  server.send( 200, "application/json", render_json() );
}

String ConfigServer::redirect() const
{
  return "<html><body><a href=\"/\">back</a></body></html>";
}

String ConfigServer::message_page( const String & title, const String & text ) const
{
  String page;

  page += "<!doctype html><html><head><title>";
  page += html_escape( title );
  page += "</title>";
  page += STYLE;
  page += "</head><body><h1>";
  page += html_escape( title );
  page += "</h1><p>";
  page += html_escape( text );
  page += "</p><p><a href=\"/\">back to status</a></p></body></html>";

  return page;
}

/*
 * Config actions. Everything is answered with a 303 to the status page so a
 * browser form submission ends up on a fresh page and the URL does not repeat
 * the parameters on reload.
 */
void ConfigServer::handle_config()
{
  String result;

  // AddWlan=<ssid>|<pass> for scripts, AddWlanSsid/AddWlanPass for the form
  if( server.hasArg( "AddWlan" ) )
  {
    const String value = server.arg( "AddWlan" );
    const int separator = value.indexOf( '|' );

    if( separator < 0 )
    {
      result = "AddWlan needs <ssid>|<password>";
    }
    else
    {
      result = add_wlan( value.substring( 0, separator ), value.substring( separator + 1 ) );
    }
  }
  else if( server.hasArg( "AddWlanSsid" ) )
  {
    result = add_wlan( server.arg( "AddWlanSsid" ),
                       server.hasArg( "AddWlanPass" ) ? server.arg( "AddWlanPass" ) : "" );
  }
  else if( server.hasArg( "DelWlan" ) )
  {
    result = del_wlan( server.arg( "DelWlan" ) );
  }
  else if( server.hasArg( "AddTargetIP" ) )
  {
    result = add_target( server.arg( "AddTargetIP" ) );
  }
  else if( server.hasArg( "DelTargetIP" ) )
  {
    result = del_target( server.arg( "DelTargetIP" ) );
  }
  else
  {
    result = "no action";
  }

  if( result != "ok" )
  {
    server.send( 200, "text/html", message_page( "config", result ) );
    return;
  }

  server.sendHeader( "Location", "/" );
  server.send( 303, "text/html", redirect() );
}

String ConfigServer::add_wlan( const String & ssid, const String & pass )
{
  if( ssid.isEmpty() )
  {
    return "ssid must not be empty";
  }

  for( const auto & network : WIFI_NETWORKS )
  {
    if( ssid == network.ssid )
    {
      return "ssid is already compiled in (secrets.h)";
    }
  }

  if( !config.add_wlan( ssid, pass ) )
  {
    return "cannot add wlan (already present, list full, or too long)";
  }

  LOG.info( String( "wlan added: " ) + ssid );
  return "ok";
}

String ConfigServer::del_wlan( const String & ssid )
{
  if( !config.remove_wlan( ssid ) )
  {
    return "wlan not found in the runtime config";
  }

  LOG.info( String( "wlan removed: " ) + ssid );
  return "ok";
}

String ConfigServer::add_target( const String & ip )
{
  if( !DeviceConfig::valid_ip( ip ) )
  {
    return "invalid ip address";
  }

  if( is_compiled_target( ip ) )
  {
    return "target is already compiled in (secrets.h)";
  }

  if( !config.add_target( ip ) )
  {
    return "cannot add target (already present or list full)";
  }

  apply_target_to_sender( ip, true );

  LOG.info( String( "udp target added: " ) + ip );
  return "ok";
}

String ConfigServer::del_target( const String & ip )
{
  if( !config.remove_target( ip ) )
  {
    return "target not found in the runtime config";
  }

  apply_target_to_sender( ip, false );

  LOG.info( String( "udp target removed: " ) + ip );
  return "ok";
}

/*
 * The broadcast address and the compile time targets are always in the
 * sender, so only reach into it for the runtime list.
 */
void ConfigServer::apply_target_to_sender( const String & ip, bool add )
{
  if( !send_action )
  {
    return;
  }

  IPAddress address;

  if( !address.fromString( ip ) )
  {
    return;
  }

  if( add )
  {
    send_action->add_server_ip( address );
  }
  else
  {
    send_action->remove_server_ip( address );
  }
}

String ConfigServer::html_escape( const String & text )
{
  String out;
  out.reserve( text.length() + 8 );

  for( unsigned i = 0; i < text.length(); i++ )
  {
    const char c = text[i];

    switch( c )
    {
      case '<':  out += "&lt;";  break;
      case '>':  out += "&gt;";  break;
      case '&':  out += "&amp;"; break;
      case '"':  out += "&quot;"; break;
      default:   out += c;       break;
    }
  }

  return out;
}

String ConfigServer::render_page() const
{
  String page;

  page += "<!doctype html><html><head><meta charset=\"utf-8\">";
  page += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
  page += "<title>RemoteTemperatureSensor</title>";
  page += STYLE;
  page += "</head><body>";

  page += "<h1>RemoteTemperatureSensor</h1>";
  page += render_state();

  page += "<h2>add udp target</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddTargetIP\" placeholder=\"192.168.1.10\" size=\"18\">"
          "<input type=\"submit\" value=\"add\"></form>";

  page += "<h2>add wlan</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddWlanSsid\" placeholder=\"ssid\" size=\"18\">"
          "<input name=\"AddWlanPass\" placeholder=\"password\" size=\"18\">"
          "<input type=\"submit\" value=\"add\"></form>";

  page += "<p class=\"muted\">also available as: "
          "<code>/config?AddTargetIP=&lt;ip&gt;</code>, "
          "<code>/config?AddWlan=&lt;ssid&gt;|&lt;pass&gt;</code>, "
          "<code>/status</code> (json)</p>";

  page += "</body></html>";

  return page;
}

/*
 * Shared between the HTML page and the JSON view.
 */
String ConfigServer::render_state() const
{
  String out;

  // ---------------------------------------------------------------- device
  const unsigned long uptime_s = millis() / 1000;

  out += "<h2>device</h2><table>";
  out += "<tr><td>mac</td><td>" + WiFi.macAddress() + "</td></tr>";
  out += "<tr><td>ip</td><td>" + WiFi.localIP().toString() + "</td></tr>";
  out += "<tr><td>rssi</td><td>" + String( WiFi.RSSI() ) + " dBm</td></tr>";
  out += "<tr><td>uptime</td><td>" + String( uptime_s / 3600 ) + " h " +
         String( ( uptime_s / 60 ) % 60 ) + " min " + String( uptime_s % 60 ) + " s</td></tr>";
  out += "<tr><td>reset reason</td><td>" + html_escape( reset_reason ) + "</td></tr>";
  out += "<tr><td>free heap</td><td>" + String( ESP.getFreeHeap() ) + " bytes</td></tr>";
  out += "</table>";

  // --------------------------------------------------------------- sensors
  out += "<h2>sensors</h2><table>";
  out += "<tr><th>#</th><th>gpio</th><th>state</th><th>temp</th><th>hum</th><th>detail</th></tr>";

  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
    const DhtReader::Reading &r = dht.reading( i );

    const String state = r.valid ? "ok" : "no reading";
    const String temp = r.valid ? String( r.temp_celsius, 2 ) + " °C" : "-";
    const String hum = r.valid ? String( r.humidity, 2 ) + " %" : "-";

    String detail = DhtReader::result_name( r.last_result );

    if( r.valid )
    {
      detail = "age " + String( ( millis() - r.updated_at ) / 1000 ) + " s";
    }

    out += "<tr><td>" + String( i ) + "</td><td>" + String( dht.sensor_pin( i ) ) +
           "</td><td" + ( r.valid ? "" : " class=\"warn\"" ) + ">" + state +
           "</td><td>" + temp + "</td><td>" + hum +
           "</td><td class=\"muted\">" + html_escape( detail ) + "</td></tr>";
  }

  out += "</table>";

  // ------------------------------------------------------------------ send
  out += "<h2>udp targets</h2>";

  if( send_action )
  {
    out += "<p class=\"muted\">sent " + String( send_action->sent_count() ) +
           ", failed " + String( send_action->failed_count() ) + ", port " +
           String( UDP_PORT ) + ", every " + String( SEND_INTERVAL_MS / 1000 ) + " s</p>";
  }
  else
  {
    out += "<p class=\"warn\">not connected</p>";
  }

  out += "<table>";

  unsigned listed = 0;

  if( send_action )
  {
    for( const auto & ip : send_action->targets() )
    {
      const String text = ip.toString();
      const bool runtime = config.find_target( text ) >= 0;

      String source = "compiled";

      if( runtime )
      {
        source = "nvs";
      }
      else if( ip == IPAddress( (uint32_t)WiFi.localIP() | ~(uint32_t)WiFi.subnetMask() ) )
      {
        source = "broadcast";
      }

      out += "<tr><td>" + text + "</td><td class=\"muted\">" + source + "</td><td>";

      if( runtime )
      {
        out += "<form action=\"/config\" style=\"margin:0\">"
               "<input type=\"hidden\" name=\"DelTargetIP\" value=\"" + text + "\">"
               "<input type=\"submit\" value=\"remove\"></form>";
      }

      out += "</td></tr>";
      listed++;
    }
  }
  else
  {
    for( unsigned i = 0; i < config.target_count(); i++ )
    {
      const String text = config.target( i );

      out += "<tr><td>" + text + "</td><td class=\"muted\">nvs</td><td>"
             "<form action=\"/config\" style=\"margin:0\">"
             "<input type=\"hidden\" name=\"DelTargetIP\" value=\"" + text + "\">"
             "<input type=\"submit\" value=\"remove\"></form></td></tr>";
      listed++;
    }
  }

  if( listed == 0 )
  {
    out += "<tr><td class=\"muted\">no targets</td><td></td><td></td></tr>";
  }

  out += "</table>";

  // ------------------------------------------------------------------ wifi
  out += "<h2>wlan</h2><table>";

  const String current_ssid = WiFi.SSID();

  for( const auto & network : WIFI_NETWORKS )
  {
    const bool active = current_ssid == network.ssid;

    out += "<tr><td>" + html_escape( network.ssid ) + "</td>"
           "<td class=\"muted\">compiled in</td><td>" +
           ( active ? "connected" : "" ) + "</td></tr>";
  }

  for( unsigned i = 0; i < config.wlan_count(); i++ )
  {
    const String ssid = config.wlan( i ).ssid;
    const bool active = current_ssid == ssid;

    out += "<tr><td>" + html_escape( ssid ) + "</td><td class=\"muted\">nvs</td><td>" +
           ( active ? "connected" : "" ) +
           "<form action=\"/config\" style=\"margin:0\">"
           "<input type=\"hidden\" name=\"DelWlan\" value=\"" + html_escape( ssid ) + "\">"
           "<input type=\"submit\" value=\"remove\"></form></td></tr>";
  }

  if( config.wlan_count() == 0 )
  {
    out += "<tr><td class=\"muted\">no runtime wlan</td><td></td><td></td></tr>";
  }

  out += "</table>";

  return out;
}

String ConfigServer::render_json() const
{
  String out;

  out += "{\"mac\":\"" + WiFi.macAddress() + "\"";
  out += ",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  out += ",\"rssi\":" + String( WiFi.RSSI() );
  out += ",\"uptime_s\":" + String( millis() / 1000 );
  out += ",\"reset_reason\":\"" + reset_reason + "\"";
  out += ",\"free_heap\":" + String( ESP.getFreeHeap() );
  out += ",\"power_cycles\":" + String( dht.get_power_cycles() );

  out += ",\"sensors\":[";

  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
    const DhtReader::Reading &r = dht.reading( i );

    if( i > 0 )
    {
      out += ",";
    }

    out += "{\"index\":" + String( i );
    out += ",\"gpio\":" + String( dht.sensor_pin( i ) );
    out += ",\"valid\":" + String( r.valid ? "true" : "false" );

    if( r.valid )
    {
      out += ",\"temp_c\":" + String( r.temp_celsius, 2 );
      out += ",\"humidity\":" + String( r.humidity, 2 );
      out += ",\"age_s\":" + String( ( millis() - r.updated_at ) / 1000 );
    }

    out += ",\"result\":\"";
    out += DhtReader::result_name( r.last_result );
    out += "\"}";
  }

  out += "],\"targets\":[";

  bool first = true;

  if( send_action )
  {
    for( const auto & ip : send_action->targets() )
    {
      if( !first )
      {
        out += ",";
      }

      first = false;
      out += "\"" + ip.toString() + "\"";
    }
  }

  out += "],\"wlans\":[";

  first = true;

  for( const auto & network : WIFI_NETWORKS )
  {
    if( !first )
    {
      out += ",";
    }

    first = false;
    out += "\"" + String( network.ssid ) + "\"";
  }

  for( unsigned i = 0; i < config.wlan_count(); i++ )
  {
    if( !first )
    {
      out += ",";
    }

    first = false;
    out += "\"" + config.wlan( i ).ssid + "\"";
  }

  out += "],\"connected_ssid\":\"" + WiFi.SSID() + "\"";
  out += ",\"sent\":" + String( send_action ? send_action->sent_count() : 0 );
  out += ",\"failed\":" + String( send_action ? send_action->failed_count() : 0 );
  out += "}";

  return out;
}
