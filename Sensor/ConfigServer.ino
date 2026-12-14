// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "ConfigServer.h"

#include <WiFi.h>
#include <Update.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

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
    "body{margin:0;padding:1.2em;background:var(--bg);color:var(--fg);"
    "font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:14px}"
    ".wrap{width:100%}"
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(26em,1fr));"
    "gap:1em;align-items:start;margin-bottom:1em}"
    ".grid>.card{margin-bottom:0;height:100%}"
    "header{background:linear-gradient(135deg,var(--accent),var(--accent2));"
    "color:#fff;border-radius:12px;padding:1em 1.2em;margin-bottom:1.2em;"
    "box-shadow:0 6px 18px rgba(37,99,235,.25);display:flex;gap:1em;"
    "align-items:center;justify-content:space-between;flex-wrap:wrap}"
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
    "input:disabled{opacity:.45;cursor:not-allowed}"
    "input[type=submit]:disabled{background:#cbd5e1;color:#64748b;cursor:not-allowed}"
    ".maint{display:flex;gap:.5em;align-items:center;background:rgba(255,255,255,.18);"
    "border-radius:8px;padding:.4em .6em}"
    ".maint form{margin:0}"
    ".maint input[type=submit]{background:rgba(255,255,255,.95);color:var(--accent)}"
    ".locked{background:#fff7ed;border-left-color:var(--warn)}"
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

namespace
{
  String sha256_hex( const String & text )
  {
    unsigned char hash[32];

    // mbedTLS 3.x: one-shot wrapper, 0 = SHA-256 (not SHA-224)
    mbedtls_sha256( (const unsigned char*)text.c_str(), text.length(), hash, 0 );

    static const char *HEX_DIGITS = "0123456789abcdef";
    String out;

    for( unsigned i = 0; i < sizeof( hash ); i++ )
    {
      out += HEX_DIGITS[ ( hash[i] >> 4 ) & 0x0F ];
      out += HEX_DIGITS[ hash[i] & 0x0F ];
    }

    return out;
  }
}

bool ConfigServer::maintenance_active() const
{
  return maintenance_until != 0 && (long)( millis() - maintenance_until ) < 0;
}

String ConfigServer::maintenance_left() const
{
  if( !maintenance_active() )
  {
    return "";
  }

  return String( ( maintenance_until - millis() ) / 1000 ) + " s";
}

const char *ConfigServer::disabled() const
{
  return maintenance_active() ? "" : " disabled";
}

/*
 * Optional http basic auth. The password is stored as a sha256 hash, so it is
 * not readable from a flash dump. No TLS: the credentials travel in clear text
 * inside the LAN, this only keeps casual visitors out.
 */
bool ConfigServer::check_auth()
{
  if( auth_valid() )
  {
    return true;
  }

  request_auth();
  return false;
}

bool ConfigServer::auth_valid()
{
  if( !config.has_password() )
  {
    return true;
  }

  if( !server.hasHeader( "Authorization" ) )
  {
    return false;
  }

  const String header = server.header( "Authorization" );

  if( !header.startsWith( "Basic " ) )
  {
    return false;
  }

  const String encoded = header.substring( 6 );

  unsigned char decoded[128];
  size_t decoded_len = 0;

  if( mbedtls_base64_decode( decoded, sizeof( decoded ) - 1, &decoded_len,
                             (const unsigned char*)encoded.c_str(), encoded.length() ) != 0 )
  {
    return false;
  }

  decoded[decoded_len] = 0;

  String credentials = (const char*)decoded;
  const int separator = credentials.indexOf( ':' );

  if( separator < 0 )
  {
    return false;
  }

  const String user = credentials.substring( 0, separator );
  const String password = credentials.substring( separator + 1 );

  return user == HTTP_USER && sha256_hex( password ) == config.password_hash_value();
}

void ConfigServer::request_auth()
{
  server.sendHeader( "WWW-Authenticate", "Basic realm=\"RemoteTemperatureSensor\"" );
  server.send( 401, "text/plain", "authentication required" );
}

/*
 * An OTA endpoint lets anyone who can reach it replace the firmware, so it
 * needs all three: a configured password, an authenticated client and
 * maintenance mode (which switches itself off again).
 */
bool ConfigServer::ota_permitted()
{
  return config.has_password() && maintenance_active() && auth_valid();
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
    server.on( "/update", HTTP_POST,
               [this]() { handle_update_done(); },
               [this]() { handle_update_upload(); } );
    // in provisioning mode every unknown URL (the OS captive portal probes)
    // redirects to the config page
    server.onNotFound( [this]() {
      if( ap_mode )
      {
        server.sendHeader( "Location", "http://" + local_ip().toString() + "/" );
        server.send( 302, "text/html", redirect() );
        return;
      }

      server.send( 404, "text/plain", "not found" );
    } );

    handlers_registered = true;
  }

  server.begin();

  LOG.info( String( "http config on port " ) + String( WEB_SERVER_PORT ) + " http://" +
            local_ip().toString() + "/" );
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
  if( !check_auth() )
  {
    return;
  }

  server.send( 200, "text/html", render_page() );
}

void ConfigServer::handle_status()
{
  if( !check_auth() )
  {
    return;
  }

  server.send( 200, "application/json", render_json() );
}

/*
 * Called by the WebServer for every chunk of the multipart upload. The
 * completion handler (handle_update_done) sends the response.
 */
void ConfigServer::handle_update_upload()
{
  HTTPUpload &upload = server.upload();

  if( upload.status == UPLOAD_FILE_START )
  {
    ota_started = false;
    ota_failed = false;

    if( !ota_permitted() )
    {
      LOG.warn( "ota upload refused" );
      ota_failed = true;
      return;
    }

    LOG.info( String( "ota upload start: " ) + upload.filename +
              " (" + String( upload.totalSize ) + " bytes)" );

    if( !Update.begin( UPDATE_SIZE_UNKNOWN ) )
    {
      ota_failed = true;
      LOG.error( String( "ota begin failed: " ) + Update.errorString() );
      return;
    }

    ota_started = true;
  }
  else if( upload.status == UPLOAD_FILE_WRITE )
  {
    if( !ota_started || ota_failed )
    {
      return;
    }

    if( Update.write( upload.buf, upload.currentSize ) != upload.currentSize )
    {
      ota_failed = true;
      LOG.error( String( "ota write failed: " ) + Update.errorString() );
    }
  }
  else if( upload.status == UPLOAD_FILE_END )
  {
    if( !ota_started || ota_failed )
    {
      return;
    }

    if( !Update.end( true ) )
    {
      ota_failed = true;
      LOG.error( String( "ota end failed: " ) + Update.errorString() );
      return;
    }

    LOG.info( String( "ota done: " ) + String( upload.totalSize ) + " bytes written" );
  }
  else if( upload.status == UPLOAD_FILE_ABORTED )
  {
    Update.abort();
    ota_started = false;
    ota_failed = true;
    LOG.warn( "ota upload aborted" );
  }
}

/*
 * Request finished: answer, then reboot into the new firmware. The running
 * partition is untouched while writing, otadata is only switched in
 * Update.end(), so an aborted upload simply boots the old firmware again.
 */
void ConfigServer::handle_update_done()
{
  if( !ota_permitted() )
  {
    server.send( 403, "text/plain",
                 "OTA needs a configured password and maintenance mode\n" );
    return;
  }

  if( !ota_started || ota_failed || Update.hasError() )
  {
    const String reason = String( "update failed: " ) + Update.errorString();

    LOG.error( reason );
    server.send( 500, "text/plain", reason + "\n" );
    return;
  }

  server.sendHeader( "Connection", "close" );
  server.send( 200, "text/plain", "update ok, rebooting\n" );

  // give the response time to leave before the restart
  delay( 300 );
  ESP.restart();
}

void ConfigServer::set_ap_mode( bool on, const String & ssid )
{
  ap_mode = on;
  ap_ssid = ssid;
}

/*
 * While the provisioning AP is up the device has no STA address at all -
 * WiFi.localIP() reports 0.0.0.0 there.
 */
IPAddress ConfigServer::local_ip() const
{
  return ap_mode ? WiFi.softAPIP() : WiFi.localIP();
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
  if( !check_auth() )
  {
    return;
  }

  // enabling maintenance mode is always allowed, everything else needs it
  if( server.hasArg( "Maintenance" ) )
  {
    const bool on = server.arg( "Maintenance" ) != "0";

    maintenance_until = on ? millis() + MAINTENANCE_TIMEOUT_MS : 0;

    LOG.info( on ? "maintenance mode on" : "maintenance mode off" );

    server.sendHeader( "Location", "/" );
    server.send( 303, "text/html", redirect() );
    return;
  }

  if( !maintenance_active() )
  {
    server.send( 200, "text/html",
                 message_page( "maintenance mode is off",
                               "Enable maintenance mode to change anything." ) );
    return;
  }

  String result;
  bool reboot_after_config = false;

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

      if( result == "ok" && ap_mode )
      {
        reboot_after_config = true;
      }
    }
  }
  else if( server.hasArg( "AddWlanSsid" ) )
  {
    result = add_wlan( server.arg( "AddWlanSsid" ),
                       server.hasArg( "AddWlanPass" ) ? server.arg( "AddWlanPass" ) : "" );

    // provisioned: leave the access point and boot into normal operation
    if( result == "ok" && ap_mode )
    {
      reboot_after_config = true;
    }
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
  else if( server.hasArg( "SetRef" ) )
  {
    result = set_reference( server.arg( "SetRef" ).toInt(),
                            server.hasArg( "RefValue" ) ? server.arg( "RefValue" ) : "" );
  }
  else if( server.hasArg( "ClearRef" ) )
  {
    result = clear_reference( server.arg( "ClearRef" ).toInt() );
  }
  else if( server.hasArg( "SetPassword" ) )
  {
    result = set_password( server.arg( "SetPassword" ) );
  }
  else if( server.hasArg( "ClearPassword" ) )
  {
    result = clear_password();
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

  if( reboot_after_config )
  {
    // close the connection first, then reboot into STA mode
    server.sendHeader( "Connection", "close" );
    server.send( 200, "text/html",
                 message_page( "provisioned", "WLAN stored, the device reboots "
                                               "and connects to it." ) );

    LOG.info( "wlan provisioned, rebooting" );
    delay( 500 );
    ESP.restart();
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

/*
 * The user measures the real temperature (reference) at the sensor. The offset
 * is reference - current raw reading, so it is applied to every later reading.
 */
String ConfigServer::set_reference( unsigned sensor, const String & value )
{
  if( sensor >= dht.sensor_count() )
  {
    return "sensor index out of range";
  }

  if( !dht.is_enabled( sensor ) )
  {
    return "sensor is disabled";
  }

  const DhtReader::Reading &r = dht.reading( sensor );

  if( !r.valid || isnan( r.temp_raw_celsius ) )
  {
    return "sensor has no valid reading yet, cannot calculate an offset";
  }

  const float reference = value.toFloat();

  if( reference == 0.0f && !value.startsWith( "0" ) )
  {
    return "reference is not a number";
  }

  if( !config.set_temp_reference( sensor, reference, r.temp_raw_celsius ) )
  {
    return "reference out of range";
  }

  dht.set_temp_offset( sensor, config.temp_offset( sensor ) );

  LOG.info( String( "sensor " ) + String( sensor ) + " reference " +
            String( reference, 2 ) + " C, raw " +
            String( r.temp_raw_celsius, 2 ) + " C, offset " +
            String( config.temp_offset( sensor ), 2 ) + " C" );

  return "ok";
}

String ConfigServer::clear_reference( unsigned sensor )
{
  if( sensor >= dht.sensor_count() )
  {
    return "sensor index out of range";
  }

  config.clear_temp_reference( sensor );
  dht.set_temp_offset( sensor, 0 );

  LOG.info( String( "sensor " ) + String( sensor ) + " reference cleared" );
  return "ok";
}

String ConfigServer::set_password( const String & password )
{
  if( password.isEmpty() )
  {
    return "password must not be empty (use clear password instead)";
  }

  config.set_password_hash( sha256_hex( password ) );

  LOG.info( "http password set" );
  return "ok";
}

String ConfigServer::clear_password()
{
  config.clear_password();

  LOG.info( "http password cleared" );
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

  const char *dis = disabled();

  if( dht.is_enabled( sensor ) )
  {
    return "<form action=\"/config\" style=\"margin:0\">"
           "<input type=\"hidden\" name=\"DisableSensor\" value=\"" + index + "\">"
           "<input type=\"submit\" class=\"del\" value=\"disable\"" + String( dis ) + "></form>";
  }

  return "<form action=\"/config\" style=\"margin:0\">"
         "<input type=\"hidden\" name=\"EnableSensor\" value=\"" + index + "\">"
         "<input type=\"submit\" class=\"add\" value=\"enable\"" + String( dis ) + "></form>";
}

String ConfigServer::render_page() const
{
  const String name = config.effective_name( WiFi.macAddress() );
  const char *dis = disabled();

  String page;

  page += "<!doctype html><html><head><meta charset=\"utf-8\">";
  page += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
  page += "<title>" + html_escape( name ) + "</title>";
  page += STYLE;
  page += "</head><body><div class=\"wrap\">";

  page += "<header><div><h1>" + html_escape( name ) + "</h1>";
  page += "<div class=\"sub\">RemoteTemperatureSensor v" + String( FW_VERSION ) +
          " &middot; " + WiFi.macAddress() + " &middot; " + local_ip().toString() + "</div></div>";

  page += "<div class=\"maint\">";

  if( maintenance_active() )
  {
    page += "<span>maintenance " + maintenance_left() + "</span>";
    page += "<form action=\"/config\"><input type=\"hidden\" name=\"Maintenance\" value=\"0\">"
            "<input type=\"submit\" value=\"lock\"></form>";
  }
  else
  {
    page += "<span>maintenance off</span>";
    page += "<form action=\"/config\"><input type=\"hidden\" name=\"Maintenance\" value=\"1\">"
            "<input type=\"submit\" value=\"unlock\"></form>";
  }

  page += "</div></header>";

  if( !maintenance_active() )
  {
    page += "<div class=\"card locked\"><h2>read only</h2>"
            "<p>Everything below can be changed only in maintenance mode. "
            "Press <b>unlock</b> in the header - it switches itself off again "
            "after " + String( MAINTENANCE_TIMEOUT_MS / 60000 ) + " minutes.</p></div>";
  }

  page += render_state();

  page += "<div class=\"grid\">";

  page += "<div class=\"card\"><h2>device name</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"SetName\" placeholder=\"name\" size=\"20\" value=\"" +
          html_escape( name ) + "\">"
          "<input type=\"submit\" value=\"set name\"" + String( dis ) + "></form>";
  page += "<p class=\"muted\">The name is sent as <code>NAME=</code> in every "
          "datagram. Empty falls back to the compile time default from "
          "<code>secrets.h</code>, then to the MAC address.</p></div>";

  page += "<div class=\"card\"><h2>sensor power</h2>";
  page += "<p class=\"muted\">Switches the DHT22 supply off for " +
          String( DHT_POWER_OFF_MS ) + " ms. Use it to check with a multimeter "
          "whether the switch really cuts the supply.</p>";
  page += "<form action=\"/config\">"
          "<input type=\"hidden\" name=\"PowerCycle\" value=\"1\">"
          "<input type=\"submit\" class=\"del\" value=\"power cycle now\"" + String( dis ) + "></form></div>";

  page += "<div class=\"card\"><h2>add udp target</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddTargetIP\" placeholder=\"192.168.1.10\" size=\"18\">"
          "<input type=\"submit\" class=\"add\" value=\"add target\"" + String( dis ) + "></form></div>";

  page += "<div class=\"card\"><h2>add wlan</h2>";
  page += "<form action=\"/config\">"
          "<input name=\"AddWlanSsid\" placeholder=\"ssid\" size=\"18\">"
          "<input name=\"AddWlanPass\" placeholder=\"password\" size=\"18\">"
          "<input type=\"submit\" class=\"add\" value=\"add wlan\"" + String( dis ) + "></form></div>";

  page += "<div class=\"card\"><h2>firmware</h2>";
  page += "<p>running <code>" + String( FW_VERSION ) + "</code></p>";

  {
    // the page is only rendered for an authenticated request, so what is left
    // to check here is the password being configured and maintenance mode
    const bool ota_ready = config.has_password() && maintenance_active();
    const char *dis_ota = ota_ready ? "" : " disabled";

    page += "<form action=\"/update\" method=\"POST\" enctype=\"multipart/form-data\">"
            "<input type=\"file\" name=\"firmware\" accept=\".bin\"" + String( dis_ota ) + ">"
            "<input type=\"submit\" class=\"add\" value=\"upload firmware\"" + String( dis_ota ) + "></form>";

    if( !config.has_password() )
    {
      page += "<p class=\"muted\">Set an http password first - OTA stays "
              "disabled without one.</p>";
    }
    else if( !maintenance_active() )
    {
      page += "<p class=\"muted\">Enable maintenance mode to upload.</p>";
    }
  }

  page += "<p class=\"muted\">Uploads <code>build/Sensor.ino.bin</code>, the device "
          "reboots afterwards. Config and calibration live in NVS and survive. "
          "An aborted upload keeps the running firmware.</p></div>";

  page += "<div class=\"card\"><h2>http password</h2>";

  if( config.has_password() )
  {
    page += "<p>" + badge( "password set", "ok" ) +
            " user <code>" + HTTP_USER + "</code></p>";
    page += "<form action=\"/config\"><input type=\"hidden\" name=\"ClearPassword\" value=\"1\">"
            "<input type=\"submit\" class=\"del\" value=\"clear password\"" + String( dis ) + "></form>";
  }
  else
  {
    page += "<p>" + badge( "open access", "warn" ) + " every client in the LAN can "
            "read this page</p>";
  }

  page += "<form action=\"/config\">"
          "<input name=\"SetPassword\" type=\"password\" placeholder=\"new password\" size=\"18\">"
          "<input type=\"submit\" value=\"set password\"" + String( dis ) + "></form>";
  page += "<p class=\"muted\">Basic auth over plain HTTP: it keeps casual "
          "visitors out, it does not protect against sniffing.</p></div>";

  page += "</div>";  // .grid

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
  const char *dis = disabled();

  String out;

  // ---------------------------------------------------------------- device
  const unsigned long uptime_s = millis() / 1000;

  out += "<div class=\"card\"><h2>device</h2><table>";
  out += "<tr><td class=\"k\">rssi</td><td>" +
         ( ap_mode ? String( "-" ) : String( WiFi.RSSI() ) + " dBm" ) + "</td></tr>";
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
         "<th>humidity</th><th>reference</th><th>detail</th><th></th></tr>";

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
        const float offset = dht.get_temp_offset( i );

        state = badge( "ok", "ok" );
        temp = "<span class=\"big\">" + String( r.temp_celsius, 1 ) + "</span> &deg;C";

        if( offset != 0.0f )
        {
          temp += " <span class=\"muted\">(" + String( offset, 2 ) + " C offset, raw " +
                  String( r.temp_raw_celsius, 2 ) + ")</span>";
        }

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

    String reference = "<span class=\"muted\">-</span>";

    if( on )
    {
      const String index = String( i );

      if( config.has_temp_reference( i ) )
      {
        reference = String( config.temp_reference( i ), 1 ) + " &deg;C";
        reference += " <form action=\"/config\" style=\"margin:0\">"
                     "<input type=\"hidden\" name=\"ClearRef\" value=\"" + index + "\">"
                     "<input type=\"submit\" class=\"del\" value=\"clear\""
                     + String( dis ) + "></form>";
      }

      reference += "<form action=\"/config\" style=\"margin:.2em 0 0\">"
                   "<input type=\"hidden\" name=\"SetRef\" value=\"" + index + "\">"
                   "<input name=\"RefValue\" placeholder=\"real temp\" size=\"6\">"
                   "<input type=\"submit\" class=\"del\" value=\"set\""
                   + String( dis ) + "></form>";
    }

    out += "<tr><td>" + String( i ) + "</td>";
    out += "<td class=\"muted\">" + html_escape( i < SENSOR_COUNT ? SENSOR_LABELS[i] : "" ) + "</td>";
    out += "<td>" + String( dht.sensor_pin( i ) ) + "</td>";
    out += "<td>" + state + "</td><td>" + temp + "</td><td>" + hum + "</td>";
    out += "<td>" + reference + "</td>";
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
  else if( ap_mode )
  {
    out += "<p>" + badge( "provisioning", "info" ) + " add a WLAN first</p>";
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
      else if( ip == IPAddress( (uint32_t)local_ip() | ~(uint32_t)WiFi.subnetMask() ) )
      {
        source = "broadcast";
      }

      out += "<tr><td>" + text + "</td><td class=\"muted\">" + source + "</td><td>";

      if( runtime )
      {
        out += "<form action=\"/config\" style=\"margin:0\">"
               "<input type=\"hidden\" name=\"DelTargetIP\" value=\"" + text + "\">"
               "<input type=\"submit\" class=\"del\" value=\"remove\"" + String( dis ) + "></form>";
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
             "<input type=\"submit\" class=\"del\" value=\"remove\"" + String( dis ) + "></form></td></tr>";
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
           "<input type=\"submit\" class=\"del\" value=\"remove\"" + String( dis ) + "></form></td></tr>";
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

  out += "{\"firmware\":\"" + String( FW_VERSION ) + "\"";
  out += ",\"name\":\"" + config.effective_name( WiFi.macAddress() ) + "\"";
  out += ",\"mac\":\"" + WiFi.macAddress() + "\"";
  out += ",\"ip\":\"" + local_ip().toString() + "\"";
  out += ",\"rssi\":" + String( WiFi.RSSI() );
  out += ",\"uptime_s\":" + String( millis() / 1000 );
  out += ",\"reset_reason\":\"" + reset_reason + "\"";
  out += ",\"free_heap\":" + String( ESP.getFreeHeap() );
  out += ",\"power_cycles\":" + String( dht.get_power_cycles() );
  out += ",\"maintenance\":" + String( maintenance_active() ? "true" : "false" );
  out += ",\"password\":" + String( config.has_password() ? "true" : "false" );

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

    out += ",\"temp_raw_c\":" + String( isnan( r.temp_raw_celsius ) ? 0.0f : r.temp_raw_celsius, 2 );
    out += ",\"temp_offset_c\":" + String( dht.get_temp_offset( i ), 2 );
    out += ",\"reference_c\":";
    out += config.has_temp_reference( i ) ? String( config.temp_reference( i ), 2 ) : "null";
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
