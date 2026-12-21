#!/usr/bin/env bash
# Works from a source checkout and from an extracted release kit.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FW="$HERE/../firmware"
PORT="${PORT:-}"
MODE=full
DRY=0
MONITOR=0
YES=0

fail() { printf '%s\n' "$*" >&2; exit 1; }
run() {
  printf '+'
  printf ' %q' "$@"
  printf '\n'
  if [[ "$DRY" == 0 ]]; then "$@"; fi
}
usage() {
  cat <<'EOF'
Flash SQC-1 on a Vicharak Shrike-Fi (ESP32-S3FN8, 8 MB) via its UART socket.
Usage: bash flash.sh [options]
  -p, --port DEVICE   Choose a detected CH9102 port (or set PORT)
      --dry-run       Check files and USB port, print commands without writing
      --skip-fs       Upload boot, partition and app data, preserve LittleFS
      --fs-only       Replace only LittleFS on the standard SQC-1 layout
      --app-only      Release kit only, replace app0 at 0x10000
      --monitor       Open a 115200 baud serial monitor after programming
      --yes           Confirm that the selected device is your Shrike-Fi
  -h, --help          Show this help
Default full install replaces the boot data, partition table, app and LittleFS.
Back up your board first. Close Studio and serial monitors.
EOF
}
while [[ $# -gt 0 ]]; do
  case "$1" in
    -p|--port)
      [[ $# -gt 1 && -n "$2" && "$2" != -* ]] || fail "Provide a port after $1."
      PORT="$2"; shift ;;
    --skip-fs|--fs-only|--app-only)
      [[ "$MODE" == full ]] || fail "Choose only one flash mode."
      MODE="${1#--}" ;;
    --dry-run) DRY=1 ;;
    --monitor) MONITOR=1 ;;
    --yes) YES=1 ;;
    -h|--help) usage; exit 0 ;;
    *) fail "Unknown option $1. See --help." ;;
  esac
  shift
done

command -v python3 >/dev/null || fail "Install Python 3 and pyserial first."
python3 -c 'import serial.tools.list_ports' 2>/dev/null || fail "Install pyserial with python3 -m pip install pyserial."
if [[ -f "$HERE/shrike_port.py" ]]; then
  KIT=1
  SELECT="$HERE/shrike_port.py"
  cd "$HERE"
  [[ -s SHA256SUMS ]] || fail "Missing checksums. Extract the full release ZIP."
  if command -v sha256sum >/dev/null; then
    sha256sum -c SHA256SUMS
  else
    shasum -a 256 -c SHA256SUMS
  fi
  for name in bootloader partitions boot_app0 firmware littlefs; do
    [[ -s "$name.bin" ]] || fail "Missing $name.bin. Extract the full release ZIP."
  done
  if python3 -c 'import esptool; assert esptool.__version__.startswith("5.")' 2>/dev/null; then
    TOOL=(python3 -m esptool)
  elif command -v esptool >/dev/null && esptool version | grep -q '^5\.'; then
    TOOL=(esptool)
  else
    fail "Install esptool with python3 -m pip install 'esptool>=5,<6'."
  fi
else
  KIT=0
  SELECT="$HERE/../host/shrike_port.py"
  [[ -f "$FW/platformio.ini" && -f "$SELECT" ]] || fail "Use a complete checkout or the full release ZIP."
  [[ "$MODE" != app-only ]] || fail "Use --app-only from the downloaded firmware kit."
  command -v pio >/dev/null || fail "Install PlatformIO or download the prebuilt release kit."
  if [[ "$MODE" != skip-fs ]]; then
    for name in sqc_quantum sqc_mlkem; do
      [[ -s "$FW/data/fpga/$name.bin" ]] || fail "Missing $name.bin in firmware/data/fpga."
    done
  fi
fi

PORT="$(python3 "$SELECT" "$PORT")"
check_port() {
  python3 "$SELECT" "$PORT" >/dev/null
  if command -v lsof >/dev/null && lsof -t "$PORT" >/dev/null 2>&1; then
    fail "Port $PORT is busy. Close Studio and any serial monitors."
  fi
}
check_port
printf 'Shrike-Fi UART candidate %s · mode %s\n' "$PORT" "$MODE"
if [[ "$DRY" == 0 && "$YES" == 0 ]]; then
  echo "Other boards also use CH9102. Confirm this is the 8 MB Shrike-Fi you intend to overwrite."
  echo "A full install replaces boot data, the app and LittleFS. Back up any files first."
  read -r -p 'Continue [y/N]? ' reply || exit 1
  [[ "$reply" == y || "$reply" == Y ]] || fail "Cancelled before writing."
fi

if [[ "$KIT" == 1 ]]; then
  case "$MODE" in
    app-only) images=(0x10000 firmware.bin) ;;
    fs-only) images=(0x670000 littlefs.bin) ;;
    *)
      images=(0x0 bootloader.bin 0x8000 partitions.bin 0xe000 boot_app0.bin 0x10000 firmware.bin)
      if [[ "$MODE" == full ]]; then images+=(0x670000 littlefs.bin); fi ;;
  esac
  check_port
  run "${TOOL[@]}" --chip esp32s3 --port "$PORT" --baud 460800 write-flash "${images[@]}"
else
  # Finish both builds before performing the first write.
  build=(pio run -d "$FW" -e shrike_fi)
  if [[ "$MODE" != fs-only ]]; then run "${build[@]}"; fi
  if [[ "$MODE" != skip-fs ]]; then run "${build[@]}" -t buildfs; fi
  if [[ "$MODE" != skip-fs ]]; then
    check_port
    run "${build[@]}" -t uploadfs --upload-port "$PORT"
  fi
  if [[ "$MODE" != fs-only ]]; then
    check_port
    run "${build[@]}" -t upload --upload-port "$PORT"
  fi
fi
if [[ "$MONITOR" == 1 ]]; then run python3 -m serial.tools.miniterm "$PORT" 115200; fi
if [[ "$DRY" == 1 ]]; then
  echo "Dry run complete. No writes made."
else
  echo "Open https://quantum-shrike.vercel.app/studio/ and select Connect USB."
fi
