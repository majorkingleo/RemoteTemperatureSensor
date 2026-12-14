#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-FileCopyrightText: 2026 Martin Oberzalek
"""Dump the console output of the Sensor ESP32 and stop on Ctrl+C.

The board talks over UART0 through the CP2102 bridge, so the port is opened
with termios directly - no pyserial installation is needed.

Examples:
    ./serial_monitor.py                  # first /dev/ttyUSB* or /dev/ttyACM*
    ./serial_monitor.py --reset          # reboot the board, then dump the boot log
    ./serial_monitor.py /dev/ttyUSB0 -b 115200 -o console.log
"""

import argparse
import glob
import os
import select
import struct
import sys
import termios
import time

try:
    import fcntl
except ImportError:  # pragma: no cover - Linux only script
    fcntl = None

BAUD_RATES = {
    4800: termios.B4800,
    9600: termios.B9600,
    19200: termios.B19200,
    38400: termios.B38400,
    57600: termios.B57600,
    115200: termios.B115200,
    230400: termios.B230400,
    460800: termios.B460800,
    921600: termios.B921600,
}

TIOCM_DTR = getattr(termios, "TIOCM_DTR", 0x002)
TIOCM_RTS = getattr(termios, "TIOCM_RTS", 0x004)
TIOCMBIS = getattr(termios, "TIOCMBIS", 0x5416)
TIOCMBIC = getattr(termios, "TIOCMBIC", 0x5417)


def find_port():
    for pattern in ("/dev/ttyUSB*", "/dev/ttyACM*"):
        ports = sorted(glob.glob(pattern))
        if ports:
            return ports[0]
    return None


def set_modem_line(fd, bits, asserted):
    """Drive DTR/RTS. On the ESP32 dev kit RTS is wired to EN, DTR to GPIO0."""
    if fcntl is None:
        return
    try:
        fcntl.ioctl(fd, TIOCMBIS if asserted else TIOCMBIC, struct.pack("i", bits))
    except OSError:
        pass


def open_port(port, baud):
    try:
        fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    except FileNotFoundError:
        sys.exit(f"error: {port} does not exist - is the board connected?")
    except OSError as error:
        sys.exit(
            f"error: cannot open {port}: {error.strerror}\n"
            "hint: the Arduino IDE Serial Monitor keeps the port occupied,"
            " close it (or disconnect the board there) first."
        )

    attrs = termios.tcgetattr(fd)
    attrs[0] = 0  # iflag: no CR/NL translation, no flow control
    attrs[1] = 0  # oflag: raw output
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[3] = 0  # lflag: no echo, no canonical mode
    attrs[4] = attrs[5] = BAUD_RATES[baud]
    termios.tcsetattr(fd, termios.TCSANOW, attrs)

    # opening the port may assert EN, being explicit keeps the chip running
    set_modem_line(fd, TIOCM_DTR, False)
    set_modem_line(fd, TIOCM_RTS, False)
    return fd


def drain(fd, quiet=1.0, limit=10.0):
    """Read and discard until the line has been silent for `quiet` seconds.

    Opening the port resets the board through DTR/RTS, so this waits for that
    boot to finish before the deliberate reset, otherwise both boot logs merge.
    """
    start = time.monotonic()
    last_activity = start
    while time.monotonic() - start < limit:
        readable, _, _ = select.select([fd], [], [], 0.1)
        if readable:
            try:
                if not os.read(fd, 4096):
                    return
            except BlockingIOError:
                pass
            last_activity = time.monotonic()
        elif time.monotonic() - last_activity >= quiet:
            return


def reset_board(fd):
    set_modem_line(fd, TIOCM_DTR, False)  # GPIO0 high -> normal boot
    set_modem_line(fd, TIOCM_RTS, True)   # EN low -> hold in reset
    select.select([], [], [], 0.15)
    set_modem_line(fd, TIOCM_RTS, False)  # release -> boot


def dump(fd, sinks):
    while True:
        readable, _, _ = select.select([fd], [], [], 0.2)
        if not readable:
            continue
        try:
            chunk = os.read(fd, 4096)
        except BlockingIOError:
            continue
        if not chunk:
            return
        for sink in sinks:
            sink.write(chunk)
            sink.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "port", nargs="?", help="serial device, defaults to the first ttyUSB/ttyACM"
    )
    parser.add_argument(
        "-b", "--baud", type=int, default=115200, choices=sorted(BAUD_RATES),
        help="baud rate, default 115200 (must match Serial.begin)",
    )
    parser.add_argument(
        "--reset", action="store_true",
        help="pulse the reset line first so the whole boot log is captured",
    )
    parser.add_argument(
        "-o", "--output", metavar="FILE",
        help="also append the console output to FILE",
    )
    args = parser.parse_args()

    port = args.port or find_port()
    if not port:
        sys.exit("error: no /dev/ttyUSB* or /dev/ttyACM* found")

    fd = open_port(port, args.baud)
    log = open(args.output, "ab") if args.output else None
    sinks = [sys.stdout.buffer] + ([log] if log else [])

    print(
        f"listening on {port} @ {args.baud} baud - press Ctrl+C to stop",
        file=sys.stderr,
        flush=True,
    )

    try:
        if args.reset:
            drain(fd)  # drop the tail of the boot that opening the port caused
            reset_board(fd)
        dump(fd, sinks)
    except KeyboardInterrupt:
        print("\nstopped", file=sys.stderr)
    except BrokenPipeError:
        pass
    finally:
        os.close(fd)
        if log:
            log.close()


if __name__ == "__main__":
    main()
