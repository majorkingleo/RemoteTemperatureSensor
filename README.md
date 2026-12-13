# RemoteTemperatureSensor

Remote temperature/humidity sensor on an **ESP32-WROOM-32**
(AZ-Delivery ESP32 Dev Kit C V4) with up to two **DHT-22** sensors. The ESP32
broadcasts the values as UDP datagrams to a server, a NeoPixel shows the device
state.

Derived from [UselessPope-RemoteButton](../UselessPope-RemoteButton): the WiFi
handling, the UDP message format and the NeoPixel code were reused from there.

## Status

Phase 1 (firmware MVP) is implemented: the ESP32 connects to WiFi, samples the
DHT22 sensors and broadcasts readings and log lines over UDP. Phase 2 (broker
integration) and Phase 3 (HTTP config return path) are planned only, see
[docs/implementation-plan-low-cost-agent.md](docs/implementation-plan-low-cost-agent.md).

## Documentation

| Document | Content |
|----------|---------|
| [docs/plan.md](docs/plan.md) | Goal, protocol, LED states, logging strategy |
| [docs/pinning.md](docs/pinning.md) | Pin assignment and reset circuit |
| [docs/implementation-plan-low-cost-agent.md](docs/implementation-plan-low-cost-agent.md) | Phased implementation plan |

## Hardware

| Signal | GPIO |
|--------|------|
| NeoPixel data | 32 |
| Simple LED (optional) | 33 |
| DHT22 #1 data | 4 |
| DHT22 #2 data | 23 |
| DHT22 power reset | 16 |

Details, constraints and the reset circuit: [docs/pinning.md](docs/pinning.md).

## Build

```bash
./scripts/install_arduino_cli.sh --with-esp32   # arduino-cli + esp32 core + libraries
cp Sensor/secrets.h.example Sensor/secrets.h    # edit WiFi credentials + UDP targets
./scripts/compile.sh                            # compile
./scripts/compile.sh --upload -p /dev/ttyUSB0   # compile and flash
```

VS Code: `Ctrl+Shift+B` runs `Arduino: Compile` from `.vscode/tasks.json`; the
further tasks compile clean and upload.

Board: `esp32:esp32:esp32` (ESP32 Dev Module). Do **not** select a WROVER/uPesy
variant, that enables PSRAM and logs `quad_psram: PSRAM ID read error` on every
boot.

Libraries: `Adafruit NeoPixel`. The DHT22 is bit banged in `Sensor/DhtReader.ino`
on purpose - see [Sensor lockup recovery](#sensor-lockup-recovery).

## Protocol

Every datagram is one line of `;` separated `KEY=VALUE` pairs on **UDP port
22000**:

```
TIME=650922;SEQ=161;MAC=D8:BC:38:FA:EF:20;IP=192.168.1.137;ACTION=SensorReading;SENSOR=0;TEMP=21.30;HUM=45.60;VALID=1
TIME=650922;SEQ=162;MAC=D8:BC:38:FA:EF:20;IP=192.168.1.137;ACTION=Log;LEVEL=INFO;MSG=alive uptime=650 rssi=-58 power_cycles=0
```

- `TIME` is the uptime in milliseconds, the server timestamps on receipt.
- One `SensorReading` is sent per valid sensor every `SEND_INTERVAL_MS`
  (default 10 s), plus a `Log` heartbeat with uptime, RSSI, the UDP target
  count and the number of send failures. A failed read is reported as a `Log`
  warning instead of a reading.
- The first message is sent immediately after connecting, and every send is
  logged at `DEBUG` level on the serial console (`sent reading ...`,
  `sent log: alive ...`). If a datagram cannot be queued or transmitted,
  `beginPacket failed` / `endPacket failed` is printed with the target.
- `Data` messages go to the subnet broadcast address.

## Debug output

Serial console at 115200 baud:

```bash
./tools/serial_monitor.py            # dump the console
./tools/serial_monitor.py --reset    # reboot and capture the boot log
```

Log lines are `[LEVEL] message` on serial and `INFO`/`WARN`/`ERROR` are
additionally sent as `ACTION=Log` once WiFi is connected. `DEBUG` stays on the
serial console unless `LOG_DEBUG_OVER_UDP` is enabled in `Sensor/SensorConfig.h`.

## Local listener (no broker needed)

`tools/sensor_listener.py` verifies the firmware without any server:

```bash
./tools/sensor_listener.py                    # writes sensor_readings.csv + sensor.log
./tools/sensor_listener.py --raw              # print every datagram before parsing
./tools/sensor_listener.py --quiet            # no per datagram output
./tools/sensor_listener.py --port 22000 --csv /tmp/readings.csv
```

The listener prints its local addresses and a firewall reminder on startup, and
reports datagrams whose action it does not know instead of dropping them
silently.

### Nothing arrives on the PC

The firmware reports every send on the serial console, so compare the two sides:

```bash
# on the PC: do the datagrams reach the interface at all?
sudo tcpdump -ni any udp port 22000
```

- `sent ...` lines on serial and nothing in tcpdump: the packet is lost on the
  way - firewall on the PC (`sudo ufw allow 22000/udp`), or the AP blocks
  client-to-client traffic.
- nothing in tcpdump but no `failed` line either: the sensor is not connected to
  the WiFi you think, check `wifi: <ip>` and `broadcast: <ip>`.
- `beginPacket failed` / `endPacket failed` on serial: the target list is
  invalid, compare it with the listener's `local address` output.

## Configuration

Compile time settings live in `Sensor/SensorConfig.h` (pins, intervals, sensor
count). WiFi credentials and the explicit UDP targets come from
`Sensor/secrets.h`, which is git-ignored; `Sensor/secrets.h.example` is the
template.

```cpp
constexpr WifiCredential WIFI_NETWORKS[] = {
  { "MyWiFi", "secret" },
};

// unicast targets on top of the broadcast address
const char *const SERVER_TARGETS[] = {
  "192.168.1.10",
};
```

If only one DHT22 is wired, set `SENSOR_COUNT = 1` in `SensorConfig.h`.

## Sensor lockup recovery

The DHT22 occasionally stops answering and only recovers after a power cycle
(same problem as in `../pi_sensor`). After `DHT_FAILURES_BEFORE_RESET` failed
reads in a row the firmware switches `PIN_DHT_POWER` off for
`DHT_POWER_OFF_MS`, turns it back on, waits `DHT_POWER_ON_SETTLE_MS` and
resumes sampling. The number of power cycles is part of the heartbeat log line.

A sensor that never answered since boot is treated as "not connected": after
`DHT_NEVER_ANSWERED_READS` attempts it is disabled and only re-probed every
`DHT_REPROBE_MS` (5 min), so an unwired second sensor neither interrupts the
working one nor floods the log and the UDP link. A sensor that worked before is
power cycled instead.

### Why the DHT22 is read by hand

The Adafruit DHT library uses a cycle counter timeout calibrated for AVR. On an
ESP32 the loop body of `expectPulse()` is roughly 30x slower than the assumed
one cycle, so a sensor that does not answer keeps the CPU inside
`noInterrupts()` for up to ~20 seconds per failed read. That trips the ESP32
interrupt watchdog and reboots the board - visible as
`reset reason: interrupt watchdog` with no UDP traffic, because the reboot
happens before the first message is sent.

`Sensor/DhtReader.ino` implements the 40 bit transaction with microsecond
timeouts instead: a missing sensor aborts after ~200 us, a half finished
transfer after a few milliseconds.
