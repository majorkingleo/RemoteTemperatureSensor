#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-FileCopyrightText: 2026 Martin Oberzalek
"""Make the arduino-cli compilation database usable for VS Code.

arduino-cli writes build/compile_commands.json with two things that stop
cpptools from indexing the project:

1. The sketch is one concatenated translation unit
   (build/sketch/Sensor.ino.cpp), so all symbols resolve into that generated
   file instead of the real .ino sources. This script replaces that entry with
   one entry per .ino file in the sketch folder, so "Go to Definition" and
   "Find All References" land in the sources.
2. Many flags are hidden behind @response files and the ESP32 core uses
   -iprefix / -iwithprefixbefore, which cpptools does not expand. Both are
   inlined here.

Run it after any compile (scripts/compile.sh --compdb does that).
"""

import json
import pathlib
import shlex
import sys


def expand_response_files(arguments, seen=None):
    """Inline @response_file arguments, recursively."""
    if seen is None:
        seen = set()

    out = []

    for arg in arguments:
        if arg.startswith("@") and len(arg) > 1:
            path = pathlib.Path(arg[1:])

            if not path.is_file() or path in seen:
                continue

            seen.add(path)
            out.extend(expand_response_files(shlex.split(path.read_text()), seen))
            continue

        out.append(arg)

    return out


def resolve_withprefix(arguments):
    """Turn -iprefix X / -iwithprefixbefore Y into -IX/Y."""
    out = []
    prefix = None
    index = 0

    while index < len(arguments):
        arg = arguments[index]

        if arg == "-iprefix" and index + 1 < len(arguments):
            prefix = arguments[index + 1]
            index += 2
            continue

        if arg == "-iwithprefixbefore" and index + 1 < len(arguments):
            if prefix:
                out.append("-I" + prefix.rstrip("/") + "/" + arguments[index + 1])
            index += 2
            continue

        if arg.startswith("-iwithprefixbefore") and len(arg) > len("-iwithprefixbefore") and prefix:
            out.append("-I" + prefix.rstrip("/") + "/" + arg[len("-iwithprefixbefore"):])
            index += 1
            continue

        out.append(arg)
        index += 1

    return out


def strip_output(arguments):
    """Drop -o <file> and dependency flags, they mean nothing to the indexer."""
    out = []
    index = 0

    while index < len(arguments):
        arg = arguments[index]

        if arg in ("-o", "-MF", "-MT", "-MQ") and index + 1 < len(arguments):
            index += 2
            continue

        if arg in ("-MMD", "-c"):
            index += 1
            continue

        out.append(arg)
        index += 1

    return out


def main():
    repo = pathlib.Path(__file__).resolve().parent.parent
    build = repo / "build"
    db_path = build / "compile_commands.json"
    sketch_dir = repo / "Sensor"

    if not db_path.is_file():
        print(f"error: {db_path} not found - run ./scripts/compile.sh --compdb"
              " or arduino-cli compile --only-compilation-database first",
              file=sys.stderr)
        return 1

    database = json.loads(db_path.read_text())
    ino_files = sorted(sketch_dir.glob("*.ino"))

    if not ino_files:
        print(f"error: no .ino files in {sketch_dir}", file=sys.stderr)
        return 1

    result = []
    replaced = 0

    for entry in database:
        arguments = strip_output(resolve_withprefix(expand_response_files(entry["arguments"])))
        source = entry["file"]

        # the source file itself is part of the arguments, the new one is added
        # at the end below
        arguments = [a for a in arguments if a != source]

        if pathlib.Path(source).name.endswith(".ino.cpp"):
            # one entry per real sketch file, same flags
            for ino in ino_files:
                result.append({
                    "directory": entry["directory"],
                    "file": str(ino),
                    "arguments": arguments + [str(ino)],
                })
                replaced += 1
            continue

        result.append({
            "directory": entry["directory"],
            "file": source,
            "arguments": arguments + [source],
        })

    db_path.write_text(json.dumps(result, indent=1) + "\n")

    print(f"compile_commands.json: {len(database)} entries -> {len(result)} "
          f"({replaced} sketch entries for {len(ino_files)} .ino files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
