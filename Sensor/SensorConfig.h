// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2026 Martin Oberzalek

#pragma once

/*
 * Compile time configuration for the RemoteTemperatureSensor.
 *
 * Pin assignment: see docs/pinning.md
 * Protocol:       see docs/plan.md
 */

// ---------------------------------------------------------------- GPIO pins

// NeoPixel data line (RMT capable)
constexpr unsigned PIN_NEOPIXEL = 32;

// Optional plain single color LED
constexpr unsigned PIN_LED = 33;

// DHT22 data lines, one per sensor
constexpr unsigned PIN_DHT22_0 = 4;
constexpr unsigned PIN_DHT22_1 = 23;

// BOOT button of the Dev Kit (GPIO0, button pulls it to GND).
// NOTE: GPIO0 is a strapping pin - LOW at reset enters the ROM flash mode,
// so this pin is only read as an input after boot and never driven.
constexpr unsigned PIN_BUTTON_BOOT = 0;

// Debounce time for the boot button
constexpr unsigned long BUTTON_DEBOUNCE_MS = 30;

// ------------------------------------------------------- provisioning AP

// SSID of the fallback access point: <prefix>-<last 4 hex digits of the MAC>
constexpr const char *AP_SSID_PREFIX = "Sensor";

// WPA2 passphrase of the fallback access point (at least 8 characters, no
// open AP)
constexpr const char *AP_PASSWORD = "configureme";

// Holding the BOOT button this long switches to access point mode
constexpr unsigned long AP_BUTTON_HOLD_MS = 5000;

// The access point reboots into normal operation after this time
constexpr unsigned long AP_TIMEOUT_MS = 15ul * 60ul * 1000ul;

// DNS port of the captive portal
constexpr uint16_t DNS_PORT = 53;

// DHT22 power reset line (MOSFET/relay low side switch).
// HIGH = sensor powered on, LOW = sensor powered off.
constexpr unsigned PIN_DHT_POWER = 16;

// ----------------------------------------------------------------- sensors

// Number of DHT22 sensors the firmware knows about (hardware maximum).
// Which of them are actually present is a runtime setting: every sensor can be
// enabled/disabled over HTTP (persisted in NVS), so a missing sensor does not
// need a recompile.
constexpr unsigned SENSOR_COUNT = 2;

// Maximum length of the device name that is sent with every datagram
constexpr unsigned SENSOR_NAME_LENGTH = 32;

// Human readable label per sensor index, shown on the status page
constexpr const char *SENSOR_LABELS[SENSOR_COUNT] = { "inside", "outside" };

// DHT22 needs at least 2 s between two samples
constexpr unsigned long DHT_SAMPLE_INTERVAL_MS = 2500;

// Timing of one bit banged transaction, all in microseconds.
// The start signal has to hold the line low for at least 1 ms.
constexpr unsigned long DHT_START_LOW_US = 1200;

// A present sensor pulls the line low within ~20-40 us after the start signal
constexpr unsigned long DHT_RESPONSE_TIMEOUT_US = 300;

// Longest pulse of the transfer is ~80 us (bit 1 high phase)
constexpr unsigned long DHT_PULSE_TIMEOUT_US = 150;

// Bit 0 has a ~27 us high phase, bit 1 a ~70 us one
constexpr unsigned long DHT_ONE_THRESHOLD_US = 50;

// Start of the next sensor read after the previous one finished
constexpr unsigned long DHT_SENSOR_GAP_MS = 500;

// Failed reads in a row before the sensor power is cycled
constexpr unsigned DHT_FAILURES_BEFORE_RESET = 3;

// A sensor that never answered is disabled after this many attempts and only
// re-probed every DHT_REPROBE_MS, so a sensor that is not wired cannot flood
// the log and the UDP link.
constexpr unsigned DHT_NEVER_ANSWERED_READS = 4;
constexpr unsigned long DHT_REPROBE_MS = 300000;

// Warn once when power cycling this many times did not bring a sensor back:
// then the switch is probably not cutting the supply at all.
constexpr unsigned DHT_POWER_CYCLE_WARN_AFTER = 4;

// How long the sensor stays powered off during a reset
constexpr unsigned long DHT_POWER_OFF_MS = 2000;

// Time the sensor needs after power on before it can be read
constexpr unsigned long DHT_POWER_ON_SETTLE_MS = 2000;

// ---------------------------------------------------------------- firmware

// Shown on the status page, in /status and in the heartbeat, so it is visible
// which build is running after an OTA update.
constexpr const char *FW_VERSION = "1.0.0";

// -------------------------------------------------------------- http config

// admin interface (status page + config actions)
constexpr unsigned WEB_SERVER_PORT = 80;

// user name for http basic auth; the password is set over the web interface
constexpr const char *HTTP_USER = "admin";

// maintenance mode enables the config buttons and switches itself off again
// after this time, so it cannot stay open by accident
constexpr unsigned long MAINTENANCE_TIMEOUT_MS = 10ul * 60ul * 1000ul;

// --------------------------------------------------------------- networking

// UDP port of the server (same as the UselessPope-Broker ButtonListener)
constexpr unsigned UDP_PORT = 22000;

// Broadcast the sensor values and log lines every N milliseconds
constexpr unsigned long SEND_INTERVAL_MS = 10000;

// Send a Log heartbeat line together with the sensor values
constexpr bool SEND_HEARTBEAT = true;

// ------------------------------------------------------------------ logging

// Serial console baud rate
constexpr unsigned long SERIAL_BAUD = 115200;

// Encode DEBUG messages over UDP as well. Off by default: DEBUG lines explain
// what the device does right now and are only useful on the serial console,
// while INFO/WARN/ERROR carry the operational state and are always sent.
constexpr bool LOG_DEBUG_OVER_UDP = false;
