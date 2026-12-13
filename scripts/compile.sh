#!/usr/bin/env bash
#
# Compiles the Sensor sketch with the Arduino CLI.
#
#   ./scripts/compile.sh                       # compile
#   ./scripts/compile.sh --clean               # rebuild from scratch
#   ./scripts/compile.sh --upload -p /dev/ttyUSB0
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

"$arduino_cli" compile \
  --fqbn "$FQBN" \
  --warnings "$WARNINGS" \
  "$@" \
  "$SKETCH_DIR"
