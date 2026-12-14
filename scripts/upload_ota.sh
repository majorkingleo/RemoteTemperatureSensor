#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-FileCopyrightText: 2026 Martin Oberzalek
#
# Flashes a firmware image over HTTP (OTA).
#
#   ./scripts/upload_ota.sh -h 192.168.1.166 -a admin:secret
#   ./scripts/upload_ota.sh -h 192.168.1.166 -a admin:secret -f build/Sensor.ino.bin
#
# It enables maintenance mode for the upload (it switches itself off again
# after MAINTENANCE_TIMEOUT_MS), posts the image to /update and then waits for
# the device to come back with the new version.
#
set -euo pipefail

readonly REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly DEFAULT_IMAGE="${REPO_ROOT}/build/Sensor.ino.bin"

HOST=""
AUTH=""
IMAGE="$DEFAULT_IMAGE"
WAIT_SECONDS=60

usage()
{
  cat <<'EOF'
Usage: upload_ota.sh -h <host> -a <user:password> [options]

  -h <host>        device address, e.g. 192.168.1.166
  -a <user:pass>   http basic credentials (the http password set on the device)
  -f <file>        firmware image (default: build/Sensor.ino.bin)
  -t <seconds>     how long to wait for the device to come back (default: 60)
  --help           this text
EOF
}

error()
{
  printf 'error: %s\n' "$*" >&2
  exit 1
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -h) HOST="${2:-}"; shift 2 ;;
    -a) AUTH="${2:-}"; shift 2 ;;
    -f) IMAGE="${2:-}"; shift 2 ;;
    -t) WAIT_SECONDS="${2:-}"; shift 2 ;;
    --help) usage; exit 0 ;;
    *) usage; error "unknown option: $1" ;;
  esac
done

[[ -n "$HOST" ]] || { usage; error "missing -h <host>"; }
[[ -n "$AUTH" ]] || { usage; error "missing -a <user:password>"; }
[[ -f "$IMAGE" ]] || error "firmware image not found: $IMAGE (run ./scripts/compile.sh first)"

command -v curl >/dev/null 2>&1 || error "curl not found"

BASE="http://${HOST}"
CURL=(curl -sS --max-time 20 -u "$AUTH")

before="$( "${CURL[@]}" "${BASE}/status" | sed -n 's/.*"firmware":"\([^"]*\)".*/\1/p' )"
[[ -n "$before" ]] || error "cannot read the status from ${BASE} (host, credentials?)"

printf 'device firmware before: %s\n' "$before"

# maintenance mode has to be on for /update, it auto-locks after 10 minutes
"${CURL[@]}" "${BASE}/config?Maintenance=1" >/dev/null

printf 'uploading %s (%s bytes)...\n' "$IMAGE" "$(stat -c %s "$IMAGE")"

response="$( "${CURL[@]}" --max-time 120 -F "firmware=@${IMAGE}" "${BASE}/update" )"
printf '%s\n' "$response"

case "$response" in
  *"update ok"*)
    ;;
  *)
    error "the device rejected the upload"
    ;;
esac

printf 'waiting up to %s s for the device to reboot...\n' "$WAIT_SECONDS"

deadline=$(( $(date +%s) + WAIT_SECONDS ))

while [[ $(date +%s) -lt $deadline ]]; do
  sleep 2

  after="$( "${CURL[@]}" "${BASE}/status" 2>/dev/null | sed -n 's/.*"firmware":"\([^"]*\)".*/\1/p' || true )"

  if [[ -n "$after" && "$after" != "$before" ]]; then
    printf 'device is back, firmware: %s (was %s)\n' "$after" "$before"
    exit 0
  fi
done

error "the device did not come back with a new version within ${WAIT_SECONDS} s"
