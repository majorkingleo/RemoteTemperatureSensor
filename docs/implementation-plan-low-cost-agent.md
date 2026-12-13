# Implementation Plan — Low-Cost Agent

> **Status:** Phase 0 and Phase 1 are implemented (see the commit history).
> Phase 2 and Phase 3 are still open.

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
- **Keep** `MultiWiFi.*`, `SendAction.*`, `CommandClient.*`,
  `LedCommandSequence.*` (needed again in Phase 3).
- Rename `RemoteButton.ino` → `Sensor.ino`.

### 1.2 Add files

| File | Purpose |
|------|---------|
| `Sensor/Sensor.ino` | `setup()` / `loop()`: WiFi, DHT22 reads, UDP send, LED state machine |
| `Sensor/secrets.h` | `#define WIFI_SSID_1 ...` / `#define WIFI_PASS_1 ...` (git-ignored) |
| `Sensor/SensorConfig.h` | Pin numbers, broadcast interval, sensor count, port 22000 |
| `Sensor/DhtReader.h` | Thin wrapper around the Adafruit DHT library (non-blocking-ish, retry + valid flag) |

### 1.3 `Sensor.ino` behavior

1. `Serial.begin(115200)`; log reset reason (copy from RemoteButton).
2. `MultiWiFi` with networks from `secrets.h`.
3. NeoPixel on `PIN_NEOPIXEL` (default GPIO32); simple LED on `PIN_LED`
   (default GPIO33, optional); DHT22 power reset on `PIN_DHT_POWER`
   (default GPIO16).
4. Read up to 2× DHT22 (default GPIO4, GPIO22) with ≥ 2 s spacing.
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

## Phase 3 — config return path (optional, last)

Load the `remote-button-architecture` skill again.

### 3.1 Extend `CommandClient`

Reuse the RemoteButton port-80 server. Add a minimal path check before the
existing `Command=Value` scan:

- `GET /` → serve a tiny HTML admin page (embedded `PROGMEM` string) later.
- `GET /config?...` → parse config commands.

### 3.2 Config commands (final set)

```
AddTargetIP=<ip>            # add explicit UDP server target (unicast)
AddWlan=<ssid>|<password>   # add WiFi credentials at runtime
```

Both append to lists; no interval/port config.

### 3.3 Persist with `Preferences` (NVS)

Store under namespace `"sensor"`:

- `target_ip_<n>`, `target_count`
- `wlan_ssid_<n>`, `wlan_pass_<n>`, `wlan_count`

Write only when a command changes a value. On boot, load these and merge with
`secrets.h` (compile-time entries first, runtime entries appended).

### 3.4 Optional admin page

Only after 3.1–3.3 work. `GET /` returns a minimal HTML form that submits to
`/config?AddTargetIP=...` and `/config?AddWlan=...`.

---

## Cost-saving rules for the agent

1. **Copy first.** Start from `Sensor/` (Phase 0), not from scratch.
2. **Libraries over ports.** Adafruit DHT + Adafruit NeoPixel; no STM32 port.
3. **One protocol.** UDP `KEY=VALUE;...` for data, HTTP `Command=Value` for
   config. Do not invent a second format.
4. **Python before C++.** Validate the firmware against `sensor_listener.py`
   before changing the broker.
5. **One broker change.** New `SENSOR_READING` struct + one `ACTION` dispatch
   branch. No new thread, no archive table for v2.
6. **Defer the admin page.** It is the last, optional step; `curl`/`wget` can
   drive the config commands until then.
7. **Load skills lazily.** Only read a `.pi/skills/*/SKILL.md` when editing that
   repo or subsystem.
