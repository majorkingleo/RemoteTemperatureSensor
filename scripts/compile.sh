#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-FileCopyrightText: 2026 Martin Oberzalek
#
# Compiles the Sensor sketch with the Arduino CLI.
#
#   ./scripts/compile.sh                       # compile
#   ./scripts/compile.sh --clean               # rebuild from scratch
#   ./scripts/compile.sh --upload -p /dev/ttyUSB0
#   ./scripts/compile.sh --compdb              # only refresh the IntelliSense
#                                              # database (build/compile_commands.json)
#
# Environment:
#   FQBN          board to build for (default: esp32:esp32:esp32)
#   WARNINGS      compiler warning level (default: default, use "none" to silence)
#   ARDUINO_CLI   path to the arduino-cli binary
#   SKETCH_DIR    sketch directory (default: <repo>/Sensor)
#
set -euo pipefail

readonly REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SKETCH_DIR="${SKETCH_DIR:-${REPO_ROOT}/Sensor}"
readonly FQBN="${FQBN:-esp32:esp32:esp32}"
readonly WARNINGS="${WARNINGS:-default}"

# A fixed build path keeps the object files between runs (much faster) and
# makes build/compile_commands.json available at a stable location for the
# VS Code C/C++ extension.
readonly BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build}"

COMPDB_ONLY=false
ARGS=()

for arg in "$@"; do
  case "$arg" in
    --compdb) COMPDB_ONLY=true ;;
    *)        ARGS+=("$arg") ;;
  esac
done

error()
{
  printf 'error: %s\n' "$*" >&2
  exit 1
}

find_arduino_cli()
{
  if [[ -n "${ARDUINO_CLI:-}" ]]; then
    printf '%s\n' "${ARDUINO_CLI}"
    return
  fi

  if command -v arduino-cli >/dev/null 2>&1; then
    command -v arduino-cli
    return
  fi

  local candidate
  for candidate in "${HOME}/.local/bin/arduino-cli" \
                   "/opt/arduino-ide/resources/app/lib/backend/resources/arduino-cli"; do
    if [[ -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return
    fi
  done

  error "arduino-cli not found - run ./scripts/install_arduino_cli.sh first"
}

[[ -d "$SKETCH_DIR" ]] || error "sketch directory not found: ${SKETCH_DIR}"

arduino_cli="$(find_arduino_cli)"

mkdir -p "$BUILD_DIR"

if [[ "$COMPDB_ONLY" == true ]]; then
  "$arduino_cli" compile \
    --fqbn "$FQBN" \
    --build-path "$BUILD_DIR" \
    --only-compilation-database \
    "$SKETCH_DIR"
else
  "$arduino_cli" compile \
    --fqbn "$FQBN" \
    --warnings "$WARNINGS" \
    --build-path "$BUILD_DIR" \
    ${ARGS[@]+"${ARGS[@]}"} \
    "$SKETCH_DIR"
fi

# turn the arduino-cli database into one the C/C++ extension can index
python3 "${REPO_ROOT}/scripts/gen_compile_commands.py"
