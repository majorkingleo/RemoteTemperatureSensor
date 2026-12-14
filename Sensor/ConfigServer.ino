#include "ConfigServer.h"

#include <WiFi.h>

#include "Logger.h"
#include "SensorConfig.h"
#include "secrets.h"

namespace
{
  constexpr const char *STYLE =
    "<style>"
    ":root{--bg:#eef2f7;--card:#fff;--fg:#1e293b;--muted:#64748b;--line:#dbe3ec;"
    "--accent:#2563eb;--accent2:#06b6d4;--ok:#059669;--bad:#dc2626;--warn:#d97706;"
    "--okbg:#dcfce7;--badbg:#fee2e2;--warnbg:#fef3c7}"
    "*{box-sizing:border-box}"
    "body{margin:0;padding:1.4em;background:var(--bg);color:var(--fg);"
    "font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:14px}"
    ".wrap{max-width:56em;margin:0 auto}"
    "header{background:linear-gradient(135deg,var(--accent),var(--accent2));"
    "color:#fff;border-radius:12px;padding:1em 1.2em;margin-bottom:1.2em;"
    "box-shadow:0 6px 18px rgba(37,99,235,.25)}"
    "header h1{margin:0;font-size:1.35em;letter-spacing:.02em}"
    "header .sub{opacity:.9;font-size:.85em;margin-top:.25em}"
    ".card{background:var(--card);border-radius:10px;padding:.9em 1.1em;"
    "margin-bottom:1em;box-shadow:0 1px 3px rgba(15,23,42,.08);"
    "border-left:4px solid var(--accent)}"
    ".card.ok{border-left-color:var(--ok)}"
    ".card.bad{border-left-color:var(--bad)}"
    ".card.warn{border-left-color:var(--warn)}"
    "h2{margin:0 0 .5em;font-size:1em;text-transform:uppercase;"
    "letter-spacing:.08em;color:var(--muted)}"
    "table{border-collapse:collapse;width:100%}"
    "th{font-size:.78em;text-transform:uppercase;letter-spacing:.06em;"
    "color:var(--muted);font-weight:600;text-align:left;padding:.2em .9em .4em 0}"
    "td{padding:.28em .9em .28em 0;border-top:1px solid var(--line);vertical-align:middle}"
    "tbody tr:hover{background:#f8fafc}"
    ".k{color:var(--muted);width:9em}"
    ".muted{color:var(--muted)}"
    ".big{font-size:1.5em;font-weight:600}"
    ".badge{display:inline-block;padding:.1em .55em;border-radius:999px;"
    "font-size:.78em;font-weight:600}"
    ".badge.ok{background:var(--okbg);color:var(--ok)}"
    ".badge.bad{background:var(--badbg);color:var(--bad)}"
    ".badge.warn{background:var(--warnbg);color:var(--warn)}"
    ".badge.info{background:#dbeafe;color:var(--accent)}"
    "form{margin:.4em 0;display:flex;gap:.4em;flex-wrap:wrap;align-items:center}"
    "input{font:inherit;padding:.35em .5em;border:1px solid var(--line);"
    "border-radius:6px;background:#fff}"
    "input[type=submit]{cursor:pointer;border:0;color:#fff;font-weight:600;"
    "padding:.4em .9em;border-radius:6px;background:var(--accent)}"
    "input[type=submit]:hover{filter:brightness(1.1)}"
    "input[type=submit].add{background:var(--ok)}"
    "input[type=submit].del{background:transparent;color:var(--bad);"
    "border:1px solid var(--bad);padding:.15em .6em;font-weight:500}"
    "input[type=submit].del:hover{background:var(--badbg)}"
    "code{background:#e8eef7;padding:.05em .35em;border-radius:4px;font-size:.9em}"
    "footer{margin:1.6em 0 .5em;color:var(--muted);font-size:.8em}"
    "</style>";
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
  else if( server.hasArg( "SetName" ) )
  {
    result = set_name( server.arg( "SetName" ) );
  }
  else if( server.hasArg( "EnableSensor" ) )
  {
    result = set_sensor( server.arg( "EnableSensor" ).toInt(), true );
  }
  else if( server.hasArg( "DisableSensor" ) )
  {
    result = set_sensor( server.arg( "DisableSensor" ).toInt(), false );
  }
  else if( server.hasArg( "PowerCycle" ) )
  {
    dht.force_power_cycle();
    result = "ok";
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

String ConfigServer::set_name( const String & name )
{
  config.set_name( name );

  if( send_action )
  {
    send_action->set_name( config.effective_name( WiFi.macAddress() ) );
  }

  LOG.info( String( "name set to '" ) + config.effective_name( WiFi.macAddress() ) + "'" );
  return "ok";
}

String ConfigServer::set_sensor( unsigned sensor, bool enabled )
{
  if( sensor >= dht.sensor_count() )
  {
    return "sensor index out of range";
  }

  config.set_sensor_enabled( sensor, enabled );
  dht.set_enabled( sensor, enabled );

  return "ok";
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

String ConfigServer::badge( const String & text, const char *kind ) const
{
  return "<span class=\"badge " + String( kind ) + "\">" + html_escape( text ) + "</span>";
}

String ConfigServer::sensor_controls( unsigned sensor ) const
{
  const String index = String( sensor );

  if( dht.is_enabled( sensor ) )
  {
    return "<form action=\"/config\" style=\"margin:0\">"
           "<input type=\"hidden\" name=\"DisableSensor\" value=\"" + index + "\">"
           "<input type=\"submit\" class=\"del\" value=\"disable\"></form>";
  }

  return "<form action=\"/config\" style=\"margin:0\">"
         "<input type=\"hidden\" name=\"EnableSensor\" value=\"" + index + "\">"
         "<input type=\"submit\" class=\"add\" value=\"enable\"></form>";
}

String ConfigServer::render_page() const
{
  const String name = config.effective_name( WiFi.macAddress() );

  String page;

  page += "<!doctype html><html><head><meta charset=\"utf-8\">";
  page += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
  page += "<title>" + html_escape( name ) + "</title>";
  page += STYLE;
  page += "</head><body><div class=\"wrap\">";

  page += "<header><h1>" + html_escape( name ) + "</h1>";
  page += "<div class=\"sub\">RemoteTemperatureSensor &middot; " +
          WiFi.macAddress() + " &middot; " + WiFi.localIP().toString() + "</div>";
  page += "</header>";

  page += render_state();

  page += "<div class=\"card\"><h2>device name</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"SetName\" placeholder=\"name\" size=\"20\" value=\"" +
          html_escape( name ) + "\">"
          "<input type=\"submit\" value=\"set name\"></form>";
  page += "<p class=\"muted\">The name is sent as <code>NAME=</code> in every "
          "datagram. Empty falls back to the compile time default from "
          "<code>secrets.h</code>, then to the MAC address.</p></div>";

  page += "<div class=\"card\"><h2>sensor power</h2>";
  page += "<p class=\"muted\">Switches the DHT22 supply off for " +
          String( DHT_POWER_OFF_MS ) + " ms. Use it to check with a multimeter "
          "whether the switch really cuts the supply.</p>";
  page += "<form action=\"/config\">"
          "<input type=\"hidden\" name=\"PowerCycle\" value=\"1\">"
          "<input type=\"submit\" class=\"del\" value=\"power cycle now\"></form></div>";

  page += "<div class=\"card\"><h2>add udp target</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddTargetIP\" placeholder=\"192.168.1.10\" size=\"18\">"
          "<input type=\"submit\" class=\"add\" value=\"add target\"></form></div>";

  page += "<div class=\"card\"><h2>add wlan</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddWlanSsid\" placeholder=\"ssid\" size=\"18\">"
          "<input name=\"AddWlanPass\" placeholder=\"password\" size=\"18\">"
          "<input type=\"submit\" class=\"add\" value=\"add wlan\"></form></div>";

  page += "<footer>also available as <code>/config?SetName=&lt;name&gt;</code>, "
          "<code>/config?AddTargetIP=&lt;ip&gt;</code>, "
          "<code>/config?AddWlan=&lt;ssid&gt;|&lt;pass&gt;</code>, "
          "<code>/config?EnableSensor=&lt;n&gt;</code>, "
          "<code>/config?PowerCycle=1</code> and "
          "<code>/status</code> (json)</footer>";

  page += "</div></body></html>";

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

  out += "<div class=\"card\"><h2>device</h2><table>";
  out += "<tr><td class=\"k\">rssi</td><td>" + String( WiFi.RSSI() ) + " dBm</td></tr>";
  out += "<tr><td class=\"k\">uptime</td><td>" + String( uptime_s / 3600 ) + " h " +
         String( ( uptime_s / 60 ) % 60 ) + " min " + String( uptime_s % 60 ) + " s</td></tr>";
  out += "<tr><td class=\"k\">reset reason</td><td>" +
         badge( reset_reason, reset_reason == "power-on" || reset_reason == "software restart"
                               ? "ok" : "warn" ) + "</td></tr>";
  out += "<tr><td class=\"k\">wlan</td><td>" + html_escape( WiFi.SSID() ) + "</td></tr>";
  out += "<tr><td class=\"k\">free heap</td><td>" + String( ESP.getFreeHeap() ) +
         " bytes</td></tr>";
  out += "</table></div>";

  // --------------------------------------------------------------- sensors
  out += "<div class=\"card\"><h2>sensors</h2><table>";
  out += "<tr><th>#</th><th>name</th><th>gpio</th><th>state</th><th>temp</th>"
         "<th>humidity</th><th>detail</th><th></th></tr>";

  unsigned enabled_count = 0;

  for( unsigned i = 0; i < dht.sensor_count(); i++ )
  {
    const DhtReader::Reading &r = dht.reading( i );
    const bool on = dht.is_enabled( i );

    String state;
    String temp = "-";
    String hum = "-";
    String detail;

    if( !on )
    {
      state = badge( "disabled", "info" );
      detail = "not present";
    }
    else
    {
      enabled_count++;

      if( r.valid )
      {
        state = badge( "ok", "ok" );
        temp = "<span class=\"big\">" + String( r.temp_celsius, 1 ) + "</span> &deg;C";
        hum = "<span class=\"big\">" + String( r.humidity, 1 ) + "</span> %";
        detail = "age " + String( ( millis() - r.updated_at ) / 1000 ) + " s, " +
                 DhtReader::describe( r );
      }
      else
      {
        state = badge( "no reading", "bad" );
        detail = DhtReader::describe( r );

        if( dht.in_failure_run( i ) )
        {
          detail += ", down " + String( dht.down_for_ms( i ) / 1000 ) + " s, " +
                    String( dht.power_cycles_in_run( i ) ) + " power cycle(s)";
        }
      }
    }

    out += "<tr><td>" + String( i ) + "</td>";
    out += "<td class=\"muted\">" + html_escape( i < SENSOR_COUNT ? SENSOR_LABELS[i] : "" ) + "</td>";
    out += "<td>" + String( dht.sensor_pin( i ) ) + "</td>";
    out += "<td>" + state + "</td><td>" + temp + "</td><td>" + hum + "</td>";
    out += "<td class=\"muted\">" + html_escape( detail ) + "</td>";
    out += "<td>" + sensor_controls( i ) + "</td></tr>";
  }

  out += "</table>";

  if( enabled_count == 0 )
  {
    out += "<p class=\"muted\">No sensor enabled - only the heartbeat is sent.</p>";
  }

  out += "</div>";

  // ------------------------------------------------------------------ send
  out += "<div class=\"card\"><h2>udp targets</h2>";

  if( send_action )
  {
    const unsigned long failed = send_action->failed_count();

    out += "<p>" + badge( "port " + String( UDP_PORT ), "info" ) + " " +
           badge( "every " + String( SEND_INTERVAL_MS / 1000 ) + " s", "info" ) + " " +
           badge( "sent " + String( send_action->sent_count() ), "ok" ) + " " +
           badge( "failed " + String( failed ), failed == 0 ? "ok" : "bad" ) + "</p>";
  }
  else
  {
    out += "<p>" + badge( "not connected", "bad" ) + "</p>";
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
               "<input type=\"submit\" class=\"del\" value=\"remove\"></form>";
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
             "<input type=\"submit\" class=\"del\" value=\"remove\"></form></td></tr>";
      listed++;
    }
  }

  if( listed == 0 )
  {
    out += "<tr><td class=\"muted\">no targets</td><td></td><td></td></tr>";
  }

  out += "</table></div>";

  // ------------------------------------------------------------------ wifi
  out += "<div class=\"card\"><h2>wlan</h2><table>";

  const String current_ssid = WiFi.SSID();

  for( const auto & network : WIFI_NETWORKS )
  {
    const bool active = current_ssid == network.ssid;

    out += "<tr><td>" + html_escape( network.ssid ) + "</td>"
           "<td class=\"muted\">compiled</td><td>" +
           ( active ? badge( "connected", "ok" ) : String( "" ) ) + "</td></tr>";
  }

  for( unsigned i = 0; i < config.wlan_count(); i++ )
  {
    const String ssid = config.wlan( i ).ssid;
    const bool active = current_ssid == ssid;

    out += "<tr><td>" + html_escape( ssid ) + "</td><td class=\"muted\">nvs</td><td>" +
           ( active ? badge( "connected", "ok" ) : String( "" ) ) +
           "<form action=\"/config\" style=\"margin:0\">"
           "<input type=\"hidden\" name=\"DelWlan\" value=\"" + html_escape( ssid ) + "\">"
           "<input type=\"submit\" class=\"del\" value=\"remove\"></form></td></tr>";
  }

  if( config.wlan_count() == 0 )
  {
    out += "<tr><td class=\"muted\">no runtime wlan</td><td></td><td></td></tr>";
  }

  out += "</table></div>";

  return out;
}

String ConfigServer::render_json() const
{
  String out;

  out += "{\"name\":\"" + config.effective_name( WiFi.macAddress() ) + "\"";
  out += ",\"mac\":\"" + WiFi.macAddress() + "\"";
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
    out += ",\"label\":\"" + String( i < SENSOR_COUNT ? SENSOR_LABELS[i] : "" ) + "\"";
    out += ",\"gpio\":" + String( dht.sensor_pin( i ) );
    out += ",\"enabled\":" + String( dht.is_enabled( i ) ? "true" : "false" );
    out += ",\"valid\":" + String( r.valid ? "true" : "false" );

    if( r.valid )
    {
      out += ",\"temp_c\":" + String( r.temp_celsius, 2 );
      out += ",\"humidity\":" + String( r.humidity, 2 );
      out += ",\"age_s\":" + String( ( millis() - r.updated_at ) / 1000 );
    }

    out += ",\"result\":\"";
    out += DhtReader::result_name( r.last_result );
    out += "\",\"detail\":\"";
    out += DhtReader::describe( r );
    out += "\",\"response_us\":" + String( r.last_response_us );
    out += ",\"min_margin_us\":" + String( r.last_min_margin_us );
    out += ",\"failed_bit\":" + String( r.last_failed_bit );
    out += "}";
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
