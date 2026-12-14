#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-FileCopyrightText: 2026 Martin Oberzalek
#
# Installs the Arduino CLI on CachyOS / Arch Linux.
#
#   ./scripts/install_arduino_cli.sh                # pacman package, user local download as fallback
#   ./scripts/install_arduino_cli.sh --pacman       # only use the repository package
#   ./scripts/install_arduino_cli.sh --download     # only use the GitHub release tarball
#   ./scripts/install_arduino_cli.sh --with-esp32   # also install the ESP32 core and needed libraries
#   ./scripts/install_arduino_cli.sh --dry-run      # print what would be executed
#
set -euo pipefail

readonly ARDUINO_CLI_REPO="arduino/arduino-cli"
readonly ESP32_INDEX_URL="https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json"
readonly INSTALL_DIR="${ARDUINO_CLI_INSTALL_DIR:-${HOME}/.local/bin}"
readonly NEEDED_LIBRARIES=("Adafruit NeoPixel")

MODE="auto"
WITH_ESP32=false
DRY_RUN=false
WORK_DIR=""

info()  { printf '==> %s\n' "$*"; }
warn()  { printf 'warning: %s\n' "$*" >&2; }
error() { printf 'error: %s\n' "$*" >&2; exit 1; }

cleanup()
{
  if [[ -n "$WORK_DIR" ]]; then
    rm -rf "$WORK_DIR"
  fi
}

trap cleanup EXIT

usage()
{
  cat <<'EOF'
Usage: install_arduino_cli.sh [options]

Installs the Arduino CLI on CachyOS / Arch Linux and optionally prepares the
toolchain needed by the Sensor sketch.

Options:
  --pacman        install the "arduino-cli" repository package (requires sudo)
  --download      install the official GitHub release into ~/.local/bin
                  (no root, used automatically when the package is unavailable)
  --with-esp32    additionally install the esp32:esp32 core and the
                  Adafruit NeoPixel library
  --dry-run       print the commands instead of executing them
  -h, --help      show this help

Without --pacman/--download the repository package is preferred and the
GitHub release is used as a fallback.
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --pacman)     MODE="pacman" ;;
    --download)   MODE="download" ;;
    --with-esp32) WITH_ESP32=true ;;
    --dry-run)    DRY_RUN=true ;;
    -h|--help)    usage; exit 0 ;;
    *)            usage; error "unknown option: $1" ;;
  esac
  shift
done

run()
{
  if [[ "$DRY_RUN" == true ]]; then
    printf '  [dry-run]'
    printf ' %q' "$@"
    printf '\n'
  else
    "$@"
  fi
}

if [[ "$(id -u)" -eq 0 ]]; then
  SUDO=()
else
  SUDO=(sudo)
fi

check_arch_linux()
{
  local id_like=""

  if [[ -r /etc/os-release ]]; then
    # shellcheck disable=SC1091
    id_like="$( . /etc/os-release && printf '%s' "${ID_LIKE:-} ${ID:-}" )"
  fi

  if ! command -v pacman >/dev/null 2>&1; then
    error "pacman not found - this script targets CachyOS/Arch Linux (found: ${id_like:-unknown})"
  fi

  info "distribution: ${id_like:-unknown}"
}

pacman_has_package()
{
  pacman -Si arduino-cli >/dev/null 2>&1
}

install_with_pacman()
{
  if ! pacman_has_package; then
    warn "arduino-cli is not in the package database (run 'sudo pacman -Sy' if the sync db is stale)"
    return 1
  fi

  info "installing arduino-cli with pacman"
  run "${SUDO[@]}" pacman -S --needed --noconfirm arduino-cli
}

release_asset_name()
{
  case "$(uname -m)" in
    x86_64|amd64)  printf 'Linux_64bit' ;;
    aarch64|arm64) printf 'Linux_ARM64' ;;
    armv6l)        printf 'Linux_ARMv6' ;;
    armv7l)        printf 'Linux_ARMv7' ;;
    i?86)          printf 'Linux_32bit' ;;
    *)             error "unsupported architecture: $(uname -m)" ;;
  esac
}

latest_release_tag()
{
  local url

  url="$(curl -fsSLI -o /dev/null -w '%{url_effective}' "https://github.com/${ARDUINO_CLI_REPO}/releases/latest")" ||
    error "cannot reach github.com to resolve the latest release"

  printf '%s\n' "${url##*/}"
}

install_with_download()
{
  local tag version asset asset_file url checksum_url

  tag="$(latest_release_tag)"
  version="${tag#v}"
  asset="$(release_asset_name)"
  asset_file="arduino-cli_${version}_${asset}.tar.gz"
  url="https://github.com/${ARDUINO_CLI_REPO}/releases/download/${tag}/${asset_file}"
  checksum_url="https://github.com/${ARDUINO_CLI_REPO}/releases/download/${tag}/${version}-checksums.txt"

  info "downloading arduino-cli ${version} (${asset})"
  info "  ${url}"

  if [[ "$DRY_RUN" == true ]]; then
    printf '  [dry-run] download %s\n' "$url"
    printf '  [dry-run] download %s\n' "$checksum_url"
    printf '  [dry-run] extract arduino-cli to %s\n' "${INSTALL_DIR}"
    return 0
  fi

  WORK_DIR="$(mktemp -d)"

  curl -fsSL -o "${WORK_DIR}/${asset_file}" "$url" ||
    error "download failed: ${url}"

  if curl -fsSL -o "${WORK_DIR}/checksums.txt" "$checksum_url" 2>/dev/null; then
    if grep -q "$asset_file" "${WORK_DIR}/checksums.txt"; then
      info "verifying checksum"
      ( cd "$WORK_DIR" &&
        grep "$asset_file" checksums.txt > arduino-cli.sha256 &&
        sha256sum -c --quiet arduino-cli.sha256 ) ||
        error "checksum verification failed"
    else
      warn "checksums.txt does not list the downloaded archive, skipping verification"
    fi
  else
    warn "checksums.txt not available, skipping verification"
  fi

  tar -xzf "${WORK_DIR}/${asset_file}" -C "$WORK_DIR" arduino-cli ||
    error "cannot extract arduino-cli from the archive"

  mkdir -p "$INSTALL_DIR"
  install -m 0755 "${WORK_DIR}/arduino-cli" "${INSTALL_DIR}/arduino-cli"

  info "installed ${INSTALL_DIR}/arduino-cli"
}

arduino_cli()
{
  if command -v arduino-cli >/dev/null 2>&1; then
    command arduino-cli "$@"
  elif [[ -x "${INSTALL_DIR}/arduino-cli" ]]; then
    "${INSTALL_DIR}/arduino-cli" "$@"
  else
    error "arduino-cli not found after installation"
  fi
}

run_arduino_cli()
{
  if [[ "$DRY_RUN" == true ]]; then
    printf '  [dry-run] arduino-cli'
    printf ' %q' "$@"
    printf '\n'
  else
    arduino_cli "$@"
  fi
}

install_esp32_toolchain()
{
  info "installing esp32:esp32 core (this downloads several hundred MB)"
  run_arduino_cli core update-index --additional-urls "$ESP32_INDEX_URL"
  run_arduino_cli core install esp32:esp32 --additional-urls "$ESP32_INDEX_URL"

  local library
  for library in "${NEEDED_LIBRARIES[@]}"; do
    info "installing library ${library}"
    run_arduino_cli lib install "$library"
  done
}

main()
{
  check_arch_linux

  case "$MODE" in
    pacman)
      install_with_pacman || error "arduino-cli is not available via pacman"
      ;;
    download)
      install_with_download
      ;;
    auto)
      if ! install_with_pacman; then
        install_with_download
      fi
      ;;
  esac

  if [[ "$DRY_RUN" == true ]]; then
    info "dry run - nothing was changed"
    [[ "$WITH_ESP32" == true ]] && install_esp32_toolchain
    return 0
  fi

  info "installed version: $(arduino_cli version)"

  if ! command -v arduino-cli >/dev/null 2>&1; then
    warn "${INSTALL_DIR} is not in PATH - add it to your shell profile to use arduino-cli directly"
  fi

  if [[ "$WITH_ESP32" == true ]]; then
    install_esp32_toolchain
  else
    info "skipping ESP32 core - rerun with --with-esp32 if it is not installed yet"
    info "next step: ./scripts/compile.sh"
  fi
}

main "$@"
