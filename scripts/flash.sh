#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FW_DIR="$REPO_ROOT/firmware"
QUANTUM_BIN="$FW_DIR/data/fpga/sqc_quantum.bin"
MLKEM_BIN="$FW_DIR/data/fpga/sqc_mlkem.bin"

PORT="${PORT:-}"
SKIP_FS=0
FS_ONLY=0
DRY_RUN=0
MONITOR=0

usage() {
  cat <<'EOF'
Flash SQC-1 firmware and FPGA bitstreams (LittleFS) to a Vicharak Shrike-Fi.

Usage:
  ./scripts/flash.sh [options]

Options:
  -p, --port <dev>   Serial port (overrides auto-detection; or set PORT=...)
      --skip-fs      PlatformIO upload without LittleFS (may include boot and partition data)
      --fs-only      Upload LittleFS FPGA bitstreams only (skip firmware)
      --monitor      Open serial monitor (115200 baud) after flashing
      --dry-run      Validate files/port and print commands without flashing
  -h, --help         Show this help message

Examples:
  ./scripts/flash.sh
  ./scripts/flash.sh --port /dev/cu.usbserial-XXXXX
  ./scripts/flash.sh --skip-fs
  ./scripts/flash.sh --dry-run
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -p|--port)
      [[ $# -ge 2 ]] || { echo "Error: $1 requires a device path." >&2; exit 1; }
      PORT="$2"
      shift 2
      ;;
    --skip-fs)
      SKIP_FS=1
      shift
      ;;
    --fs-only)
      FS_ONLY=1
      shift
      ;;
    --dry-run)
      DRY_RUN=1
      shift
      ;;
    --monitor)
      MONITOR=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Error: Unknown option '$1'. Run with --help for usage." >&2
      exit 1
      ;;
  esac
done

if [[ "$SKIP_FS" -eq 1 && "$FS_ONLY" -eq 1 ]]; then
  echo "Error: --skip-fs and --fs-only cannot be used together." >&2
  exit 1
fi

if ! command -v pio >/dev/null 2>&1; then
  cat >&2 <<'EOF'
Error: PlatformIO CLI ('pio') was not found on PATH.
Install it with one of:
  pip3 install -U platformio
  brew install platformio
EOF
  exit 1
fi

if [[ "$SKIP_FS" -eq 0 ]]; then
  for bin in "$QUANTUM_BIN" "$MLKEM_BIN"; do
    if [[ ! -f "$bin" ]]; then
      cat >&2 <<EOF
Error: Missing FPGA bitstream: $bin
Either restore the prebuilt files from git or run 'make bitstreams' first.
EOF
      exit 1
    fi
  done
fi

detect_port() {
  local matches=()
  local pattern path
  shopt -s nullglob
  for pattern in \
    /dev/cu.usbserial-* \
    /dev/cu.usbmodem* \
    /dev/cu.SLAB_USBtoUART* \
    /dev/cu.wchusbserial* \
    /dev/ttyACM* \
    /dev/ttyUSB*; do
    for path in $pattern; do
      matches+=("$path")
    done
  done
  shopt -u nullglob

  if [[ ${#matches[@]} -eq 0 ]]; then
    echo "Error: No Shrike-Fi USB serial port detected." >&2
    echo "Plug in the board via USB and pass --port <device> if it uses a custom name." >&2
    exit 1
  elif [[ ${#matches[@]} -gt 1 ]]; then
    echo "Error: Multiple USB serial ports detected. Pass one explicitly with --port:" >&2
    for path in "${matches[@]}"; do
      echo "  $path" >&2
    done
    exit 1
  fi

  PORT="${matches[0]}"
}

if [[ -z "$PORT" ]]; then
  detect_port
elif [[ ! -e "$PORT" && "$DRY_RUN" -eq 1 ]]; then
  echo "Warning: unverified port '$PORT' does not exist. No hardware was detected at that path." >&2
elif [[ ! -e "$PORT" ]]; then
  echo "Error: Serial port '$PORT' does not exist." >&2
  exit 1
fi

if command -v lsof >/dev/null 2>&1 && [[ -e "$PORT" ]]; then
  if holders="$(lsof -t "$PORT" 2>/dev/null)" && [[ -n "$holders" ]]; then
    if [[ "$DRY_RUN" -eq 1 ]]; then
      echo "Warning: '$PORT' is currently in use by PID(s): $(echo "$holders" | tr '\n' ' ')"
      echo "         Stop studio_server.py or any serial monitor before flashing."
    else
      echo "Error: Serial port '$PORT' is busy (PID(s): $(echo "$holders" | tr '\n' ' '))." >&2
      echo "Stop SQC Studio (studio_server.py) or any open serial monitor and retry." >&2
      exit 1
    fi
  fi
fi

run_cmd() {
  echo "+ $*"
  if [[ "$DRY_RUN" -eq 0 ]]; then
    "$@"
  fi
}

echo "SQC-1 Flash Tool — Vicharak Shrike-Fi"
echo "  Repo : $REPO_ROOT"
echo "  Port : $PORT"
if [[ "$DRY_RUN" -eq 1 ]]; then
  echo "  Mode : DRY RUN (no changes will be written)"
fi

if [[ "$SKIP_FS" -eq 0 ]]; then
  echo ""
  echo "[1/2] Uploading LittleFS FPGA bitstreams (sqc_quantum.bin, sqc_mlkem.bin)..."
  run_cmd pio run -d "$FW_DIR" -t uploadfs --upload-port "$PORT"
fi

if [[ "$FS_ONLY" -eq 0 ]]; then
  echo ""
  echo "[2/2] Building and flashing ESP32-S3 firmware..."
  run_cmd pio run -d "$FW_DIR" -t upload --upload-port "$PORT"
fi

if [[ "$MONITOR" -eq 1 ]]; then
  echo ""
  echo "Opening serial monitor at 115200 baud (Ctrl+C to exit)..."
  run_cmd pio device monitor -p "$PORT" -b 115200
fi

echo ""
if [[ "$DRY_RUN" -eq 1 ]]; then
  echo "Dry run complete. Re-run without --dry-run to flash the board."
else
  echo "Done! Launch SQC-1 Studio with:"
  echo "  python3 host/studio_server.py"
  echo "Then open http://127.0.0.1:8765"
fi
