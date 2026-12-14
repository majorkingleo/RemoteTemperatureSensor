// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#ifndef LOGGER_H
#define LOGGER_H

#include <Arduino.h>

#include <functional>

/*
 * Logging front end.
 *
 * Every line goes to the serial console. Once a UDP sink is attached the same
 * line is additionally sent to the server, so the state of a remote sensor can
 * be observed without a serial connection.
 *
 * MSG must not contain ';' or '=' - both are separators of the KEY=VALUE
 * protocol.
 */

class Logger
{
public:
  enum class Level
  {
    DEBUG,
    INFO,
    WARN,
    ERROR
  };

  using Sink = std::function<void(Level, const String &)>;

protected:
  Sink sink;

public:
  void set_sink( Sink sink_ ) { sink = sink_; }

  void log( Level level, const String & message );

  void debug( const String & message ) { log( Level::DEBUG, message ); }
  void info( const String & message ) { log( Level::INFO, message ); }
  void warn( const String & message ) { log( Level::WARN, message ); }
  void error( const String & message ) { log( Level::ERROR, message ); }

  static const char *level_name( Level level );
  static String sanitize( const String & message );
};

extern Logger LOG;

#endif
