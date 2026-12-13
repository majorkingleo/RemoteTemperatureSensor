#!/usr/bin/env python3
"""UDP listener for the RemoteTemperatureSensor.

Receives the KEY=VALUE;... datagrams on port 22000:

- ACTION=SensorReading -> appended as one row in a CSV file
- ACTION=Log           -> printed and appended to a log file
- everything else      -> ignored

Usage:
    ./tools/sensor_listener.py
    ./tools/sensor_listener.py --port 22000 --csv sensor_readings.csv
    ./tools/sensor_listener.py --quiet
"""

import argparse
import csv
import os
import socket
import sys
import time

DEFAULT_PORT = 22000
DEFAULT_CSV = "sensor_readings.csv"
DEFAULT_LOG = "sensor.log"

# Column order of the CSV, the keys are the ones of the UDP message.
FIELDS = [
    "TIME",
    "SEQ",
    "MAC",
    "IP",
    "ACTION",
    "SENSOR",
    "TEMP",
    "HUM",
    "VALID",
]


def parse_keyvalue(line):
    """Parse 'K1=V1;K2=V2;...' into a dict."""
    message = {}

    for chunk in line.split(";"):
        if "=" not in chunk:
            continue
        key, _, value = chunk.partition("=")
        message[key.strip()] = value.strip()

    return message


def keyvalue_truncated(line):
    """True if the datagram does not end on a complete KEY=VALUE pair.

    The message is not length framed, so a datagram cut by the network shows
    up as a trailing fragment without '='.
    """
    if not line:
        return False

    last = line.split(";")[-1]
    return "=" not in last


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ip", default="0.0.0.0", help="interface to bind (default: all)")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"UDP port (default: {DEFAULT_PORT})")
    parser.add_argument("--csv", default=DEFAULT_CSV, help=f"CSV file (default: {DEFAULT_CSV})")
    parser.add_argument("--log", default=DEFAULT_LOG, help=f"log file (default: {DEFAULT_LOG})")
    parser.add_argument("--quiet", action="store_true", help="do not print every datagram")
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((args.ip, args.port))

    print(
        f"listening on udp/{args.port}, csv={args.csv}, log={args.log}",
        flush=True,
    )

    write_header = not (os.path.exists(args.csv) and os.path.getsize(args.csv) > 0)

    with open(args.csv, "a", newline="") as csv_file, open(args.log, "a") as log_file:
        writer = csv.DictWriter(csv_file, fieldnames=FIELDS)

        if write_header:
            writer.writeheader()
            csv_file.flush()

        while True:
            try:
                data, addr = sock.recvfrom(4096)
            except KeyboardInterrupt:
                break

            text = data.decode("utf-8", "replace")

            for line in text.splitlines():
                line = line.strip()

                if not line:
                    continue

                if keyvalue_truncated(line):
                    print(f"{addr[0]}:{addr[1]} truncated datagram: {line}", flush=True)
                    continue

                message = parse_keyvalue(line)
                action = message.get("ACTION")

                if action == "SensorReading":
                    row = {field: message.get(field, "") for field in FIELDS}
                    writer.writerow(row)
                    csv_file.flush()

                    if not args.quiet:
                        print(
                            f"{addr[0]}:{addr[1]} sensor={row['SENSOR']} "
                            f"temp={row['TEMP']} hum={row['HUM']} valid={row['VALID']}",
                            flush=True,
                        )

                elif action == "Log":
                    entry = (
                        f"{time.strftime('%Y-%m-%d %H:%M:%S')} "
                        f"{message.get('MAC', '?')} "
                        f"{message.get('LEVEL', 'INFO')} "
                        f"{message.get('MSG', '')}"
                    )
                    log_file.write(entry + "\n")
                    log_file.flush()

                    if not args.quiet:
                        print(f"{addr[0]}:{addr[1]} [LOG] {entry}", flush=True)

    return 0


if __name__ == "__main__":
    sys.exit(main())
