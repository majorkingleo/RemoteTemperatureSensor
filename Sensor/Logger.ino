// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#include "Logger.h"

#include "SensorConfig.h"

Logger LOG;

const char *Logger::level_name( Level level )
{
  switch( level )
  {
    case Level::DEBUG: return "DEBUG";
    case Level::INFO:  return "INFO";
    case Level::WARN:  return "WARN";
    case Level::ERROR: return "ERROR";
  }

  return "INFO";
}

/*
 * The UDP messages are KEY=VALUE pairs separated by ';', so the message text
 * must not contain either separator. Replace them instead of dropping the
 * message, a slightly mangled log line is still better than none.
 */
String Logger::sanitize( const String & message )
{
  String ret = message;
  ret.replace( "=", ":" );
  ret.replace( ";", "," );
  ret.replace( "\r", " " );
  ret.replace( "\n", " " );
  return ret;
}

void Logger::log( Level level, const String & message )
{
  const String clean = sanitize( message );

  Serial.print( "[" );
  Serial.print( level_name( level ) );
  Serial.print( "] " );
  Serial.println( clean );

  if( !sink )
  {
    return;
  }

  if( level == Level::DEBUG && !LOG_DEBUG_OVER_UDP )
  {
    return;
  }

  sink( level, clean );
}
