# Implementation Plan — Low-Cost Agent

> **Status:** Phase 0, Phase 1 and Phase 3 are implemented (see the commit
> history). Phase 2 (broker integration) is still open.

This plan tells an agent how to build the RemoteTemperatureSensor with the
fewest steps, fewest tokens, and least rework. Rule: **copy and delete, never
rewrite.**

Skills for this project are already copied into `.pi/skills/`:

- `remote-button-architecture` — the firmware skeleton we start from.
- `uselesspope-broker` — the server that will catch the data.
- `uselesspope-database` — the DB table conventions.

Load them only when touching the corresponding repository.

## Phases

Build in this order. Each phase must work before the next one starts.

1. **Phase 1 — firmware MVP** (ESP32 sends UDP; Python listener verifies it).
2. **Phase 2 — broker integration** (broker stores sensor readings in MariaDB).
3. **Phase 3 — config return path** (HTTP `AddTargetIP` / `AddWlan` + NVS;
   optional admin page).

Phase 1 has no DB and no broker changes, which keeps the cost down: the firmware
is validated against a 30-line Python listener before touching the C++ broker.

---

## Phase 0 — scaffold (copy only)

Do this once:

```bash
cp -r ../UselessPope-RemoteButton/scripts        ./scripts
cp -r ../UselessPope-RemoteButton/tools          ./tools
cp -r ../UselessPope-RemoteButton/.vscode        ./.vscode
cp -r ../UselessPope-RemoteButton/RemoteButton   ./Sensor
```

Keep the copied `scripts/compile.sh` and `.vscode/tasks.json` unchanged except
for the sketch path (`SKETCH_DIR` defaults to the old folder name; point it at
`Sensor`).

---

## Phase 1 — firmware MVP

### 1.1 Strip the RemoteButton skeleton down

In `Sensor/`:

- **Delete** `Button.h`, `Button.ino`, `CountButton.h` (no button).
- **Delete** `CommandSetButtonPressedLights.*` unless the LED should blink on
  events; the NeoPixel state machine in `Sensor.ino` can set colors directly.
- **Keep** `MultiWiFi.*`, `SendAction.*`.
- `CommandClient.*` and `LedCommandSequence.*` were dropped in Phase 3: the
  ESP32 `WebServer` library replaced the hand written server, and the LED is a
  state display, not a programmable sequence.
- Rename `RemoteButton.ino` → `Sensor.ino`.

### 1.2 Add files

| File | Purpose |
|------|---------|
| `Sensor/Sensor.ino` | `setup()` / `loop()`: WiFi, DHT22 reads, UDP send, LED state machine |
| `Sensor/secrets.h` | `#define WIFI_SSID_1 ...` / `#define WIFI_PASS_1 ...` (git-ignored) |
| `Sensor/SensorConfig.h` | Pin numbers, broadcast interval, sensor count, port 22000 |
| `Sensor/DhtReader.h` | Own DHT22 bit banging (µs timeouts, retry, power cycle, diagnostics) |

### 1.3 `Sensor.ino` behavior

1. `Serial.begin(115200)`; log reset reason (copy from RemoteButton).
2. `MultiWiFi` with networks from `secrets.h`.
3. NeoPixel on `PIN_NEOPIXEL` (default GPIO32); simple LED on `PIN_LED`
   (default GPIO33, optional); DHT22 power reset on `PIN_DHT_POWER`
   (default GPIO16).
4. Read up to 2× DHT22 (default GPIO4, GPIO23) with ≥ 2 s spacing.
5. Every broadcast interval (default 30 s) send one datagram per sensor:

```
TIME=<millis>;SEQ=<n>;MAC=<mac>;IP=<ip>;ACTION=SensorReading;SENSOR=<0|1>;TEMP=<°C>;HUM=<%>;VALID=<0|1>
```

6. LED states (Phase 1 has no server ACK, so only WiFi/sensor states):

| State | NeoPixel |
|-------|----------|
| Boot | yellow |
| WiFi connecting | red |
| WiFi connected | green |
| DHT22 read error | magenta |

7. Send UDP log messages on state changes and errors:

```
TIME=<millis>;SEQ=<n>;MAC=<mac>;IP=<ip>;ACTION=Log;LEVEL=<DEBUG|INFO|WARN|ERROR>;MSG=<text>
```

Use `millis()` for all timing, never `delay()` (same rule as RemoteButton).

### 1.4 DHT22

Use the **Adafruit DHT sensor library** (Library Manager). Do **not** port the
STM32 bit-banging code from `DewPointVentilation`.

- One read returns temp + humidity + checksum-valid flag.
- Failed checksum/timeout → `VALID=0`, retry next cycle, set magenta LED.
- Remember the DHT22 lockup problem: after N failed reads, toggle the GPIO16
  reset line to power-cycle the sensor, then retry.

### 1.5 Build & verify

```bash
./scripts/compile.sh                    # compile
./scripts/compile.sh --upload -p /dev/ttyUSB0   # flash
./tools/serial_monitor.py               # debug output
```

Then run the listener from `docs/plan.md` (copy it to `tools/sensor_listener.py`)
and confirm both CSV rows and `ACTION=Log` lines appear:

```bash
python3 tools/sensor_listener.py
# expect: listening on udp/22000, csv=sensor_readings.csv, log=sensor.log
```

Phase 1 is done when a real DHT22 reading lands in `sensor_readings.csv`.

---

## Phase 2 — broker integration

Load the `uselesspope-broker` and `uselesspope-database` skills before editing
`../UselessPope-Broker`.

### 2.1 Add the table (low cost: no new thread, no archive worker)

Sensor readings are a **log**, not a command queue, so there is no `Fetch*`
worker to drain them. Add one struct and insert directly from the existing UDP
listener.

In `src/bindtypes.h` / `bindtypes.cc`:

- Add a `SENSOR_READING` struct deriving from `BASE` with:
  - `mac_address`, `ip_address`, `seq`, `time_stamp` (same as `BUTTON_QUEUE`)
  - `sensor_index` (0/1)
  - `temp_celsius`, `humidity` (use `DECIMAL`-compatible string or double)
  - `valid` (0/1)
- Add its `CREATE TABLE` entry to `create_sql()` and keep `create.sql` in sync.

### 2.2 Route `SensorReading` in the existing UDP listener

`ButtonListener` already binds UDP 22000 and parses `KEY=VALUE;...`. Extend
`ButtonListener::received_data()`:

1. Parse the line into the `message` map (existing code).
2. If `message["ACTION"] == "SensorReading"` → build a `SENSOR_READING` row and
   `StdSqlInsert`, `commit`, return.
3. If `message["ACTION"] == "Log"` → ignore it (or `CPPDEBUG` it); never insert
   into `BUTTON_QUEUE`.
4. Otherwise keep the existing `BUTTON_QUEUE` path.

Do **not** overload `BUTTON_QUEUE` and do **not** add a second socket on the
same port. One listener, one port, dispatch by `ACTION`.

> If the sensor should use a different port later, add a `SensorListenPort`
> config key; for v2 keep 22000.

### 2.3 Rebuild

```bash
cd ../UselessPope-Broker
./reconfigure.sh && make
./broker -debug   # watch the SensorReading rows arrive
```

Verify in MariaDB:

```sql
SELECT * FROM SENSOR_READING ORDER BY idx DESC LIMIT 10;
```

Phase 2 is done when readings are visible in the DB.

---

## Phase 3 — config return path (implemented)

Status: implemented. The hand written `CommandClient` was replaced by the ESP32
`WebServer` library instead of extending it — path routing and query parsing
come for free, and dropping `CommandClient`/`LedCommandSequence` pays for most
of the flash the web server needs.

### 3.1 Files

| File | Purpose |
|------|---------|
| `Sensor/DeviceConfig.h/.ino` | NVS backed runtime WLAN + target lists, validation, add/remove |
| `Sensor/ConfigServer.h/.ino` | `WebServer` on port 80: `/` status page, `/config` actions, `/status` JSON |
| `Sensor/Sensor.ino` | merges compile time and runtime config when connecting/sending |

### 3.2 Endpoints

```
GET /          status page (device, sensors, targets, wlans, forms)
GET /status    same state as JSON
GET /config    303 redirect back to /
```

### 3.3 Config commands (final set)

```
Maintenance=1               # every other action needs this, auto-off 10 min
SetRef=<n>&RefValue=<temp>  # temperature reference -> calibration offset
ClearRef=<n>
SetPassword=<pw>            # http basic auth, sha256 hash in NVS
ClearPassword=1
SetName=<name>              # device name, sent as NAME= in every datagram
EnableSensor=<n>            # DHT22 n is present
DisableSensor=<n>           # DHT22 n is not present
AddTargetIP=<ip>            # add explicit UDP target (unicast, IP only)
DelTargetIP=<ip>            # remove a runtime target
AddWlanSsid=<ssid>&AddWlanPass=<pass>
AddWlan=<ssid>|<password>   # same, for scripts (url encode the '|')
DelWlan=<ssid>              # remove a runtime wlan
```

No interval/port config. `SENSOR_COUNT` stays the compile time maximum; which
sensors are present is a runtime flag (`sensor_mask`), so an absent sensor needs
no recompile and produces no warnings.

### 3.4 Persistence (NVS)

Namespace `"sensor"`:

- `name` (empty = compile time default from `secrets.h`, then MAC)
- `ref_value_<n>`, `ref_raw_<n>` (temperature reference, offset = value - raw)
- `pw_hash` (sha256 of the http password, empty = open access)
- `sensor_mask` (bit per DHT22; unset = all compile time sensors enabled)
- `target_count`, `target_ip_<n>` (max 8)
- `wlan_count`, `wlan_ssid_<n>`, `wlan_pass_<n>` (max 8)

`Preferences` only writes when a value changes, so flash wear stays negligible.
Stale keys above the current count are removed when a list shrinks.

### 3.5 OTA update (added later)

`POST /update` accepts a multipart firmware image and writes it with the
Arduino `Update` library into the inactive app slot, then reboots. Gated by
password + maintenance mode. `scripts/upload_ota.sh` drives it from the shell
and verifies the new version afterwards. The default partition scheme already
has two 1.25 MB app slots.

### 3.6 Measured cost

| | flash | static RAM |
|---|---|---|
| Phase 1 | 924,237 B | 48,328 B |
| Phase 3 | 981,405 B | 48,816 B |
| delta | +57 KB | +0.5 KB |

Still 74% of the 1.28 MB app partition, ~278 KB heap free. Switching the
partition scheme to `no_ota` (2 MB app) would drop that to ~47% if it ever gets
tight.

