# SQC-1 — Soft Quantum Computer & PQC Lab (Vicharak Shrike-Fi)

FPGA-accelerated quantum-state simulator (`sqc_quantum.bin`) and post-quantum cryptography laboratory (`sqc_mlkem.bin` + ESP32-S3 hardware SHA-256 `SLH-DSA-SHA2-128f`) running on the **Vicharak Shrike-Fi** (`ESP32-S3FN8` + Renesas ForgeFPGA `SLG47910`).

- **Deep Dive (architecture diagrams, graphs, memory limits, labs & benchmarks):** [docs/PROJECT_GUIDE.md](docs/PROJECT_GUIDE.md)
- **Post-Quantum Cryptography Guide (Mosca, ML-KEM, NTT, SLH-DSA & hybrid key exchange diagrams):** [docs/PQC_GUIDE.md](docs/PQC_GUIDE.md)
- [Current protocol and limits](docs/PROTOCOL.md) · [Original design proposal](docs/SQC-1_SPEC.md)
- [Testing and replication](docs/TESTING.md) · [Measured results and methods](docs/TECHNICAL_REPORT.md)

## Connect a Shrike-Fi to the hosted Studio

[Open Quantum Shrike Studio](https://quantum-shrike.vercel.app/studio/index.html) in desktop Chrome or Edge. If the board already runs this firmware with both FPGA images installed, no local server or flash operation is needed.

1. Use a data cable in the **CH9102 USB-to-UART** socket. The [Shrike-Fi has two USB-C connectors](https://vicharak-in.github.io/shrike/hardware_overview.html). If you see **USB JTAG/serial debug unit** or `usbmodem101` on this board, move the cable to the other socket.
2. Close serial monitors and stop any local Studio server using the port. Select **Connect USB**, choose **USB Single Serial** (CH9102, `1A86:55D4`) and confirm the browser prompt.
3. Wait for the SQC-1 handshake. Studio selects the FPGA and runs the active circuit when it fits the board. Check **FPGA_RESIDENT** or **FPGA_TILED** in the receipt. **Verify FPGA vs ESP32** compares every amplitude. Select **Disconnect** before opening another client.

[Web Serial](https://developer.chrome.com/docs/capabilities/serial) connects the browser directly to the board at 115200 baud. The hosted page keeps board traffic on your computer. It supports quantum runs, verification, telemetry, the LED pulse and the board PQC demonstrations. The hybrid demo uses browser X25519 and a locally bundled [js-sha3 0.9.3](host/studio/vendor/LICENSE.txt) for the demo combiner. Use local Python Studio for Qiskit, raw K-PKE, or browsers without serial support.

## Try it without a board

Open [host/studio/index.html](host/studio/index.html) from a local checkout. The browser runs circuits with up to 15 wires and 64 gates, along with the optical experiments. The simulator starts before a board is connected. To force simulation only, append `?offline` to the Studio URL.

Use the editor to drag gates, undo changes, load OpenQASM, and save circuits in your browser. Pin two results of the same width to compare their full probability distributions. **Profile ×5** records wall times and individual timing receipts. The [project guide](docs/PROJECT_GUIDE.md) describes the supported gates, noise model and comparisons.

On one Shrike-Fi, median GHZ-10 board time went from **404.27 ms to 45.34 ms**. With serial readback it went from **797.63 ms to 440.09 ms**. All 1,024 amplitudes matched the ESP32 reference on every run. See the [report](docs/TECHNICAL_REPORT.md) for a second workload and the raw samples.

Run `make site` to build the interactive project page, Web Serial Studio and report in `build/site/`. Open `build/site/index.html` locally. The [Pages workflow](.github/workflows/pages.yml) supports manual deployment from `main` after GitHub Pages is configured for Actions.

---

## Local setup requirements
- **Hardware:** Vicharak Shrike-Fi board + USB data cable
- **Software:**
  - [PlatformIO CLI (`pio`)](https://platformio.org/install/cli) (`pip3 install -U platformio` or `brew install platformio`)
  - Python 3.9+ and `pyserial`. Use Python 3.12+ for the optional Qiskit check.
  - *(Optional)* `clang++` for C++ reference tests, `iverilog` for RTL simulation, and `third_party/forgefpga-flow` only if you want to rebuild the FPGA `.bin` files from Verilog (prebuilt bitstreams are already included in `firmware/data/fpga/`).

---

## Quick Start

### 1. Clone the repository
```bash
git clone https://github.com/ANKITRA-J/quantum-shrike.git
cd quantum-shrike
```

### 2. Install the Studio bridge

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r host/requirements.txt
# Optional local statevector comparison with Qiskit
python -m pip install -r host/requirements-qiskit.txt
```

### 3. Set up a fresh Shrike-Fi (bitstreams + firmware)

**Skip this step on a board that already runs the updated firmware and has the two images.** Studio uses `Q_RUN_V2`. Updated firmware also accepts the original `0x20` command. Stop Studio and serial monitors before opening the port with another tool.

The default installer replaces LittleFS contents. Back up existing files first. `--skip-fs` leaves LittleFS alone but uses PlatformIO's regular upload, which can also write boot and partition data.

Plug in your Shrike-Fi over USB and run [scripts/flash.sh](scripts/flash.sh):

```bash
chmod +x scripts/flash.sh
./scripts/flash.sh
```

This uploads both FPGA bitstreams (`sqc_quantum.bin` and `sqc_mlkem.bin`) into LittleFS and builds/flashes the `ESP32-S3` firmware.

Useful flags:
```bash
./scripts/flash.sh --dry-run                       # Check port & files without flashing
./scripts/flash.sh --port /dev/cu.usbserial-XXXXX  # Specify serial port manually
./scripts/flash.sh --skip-fs                       # Standard PlatformIO upload, skip LittleFS
./scripts/flash.sh --fs-only                       # Upload FPGA bitstreams only
./scripts/flash.sh --monitor                       # Open 115200-baud serial monitor after flash
```

### 4. Launch local Python Studio
```bash
python3 host/studio_server.py
```
Open **`http://127.0.0.1:8765`** in your browser and click **`? Guide Mode`** for a 14-step interactive walkthrough of the three labs.

> Tip: The server keeps one persistent USB-UART connection open so the ESP32-S3 does not reset on every click. Stop `studio_server.py` (`Ctrl+C`) before re-flashing the board.

---

## Target Board Summary
- **MCU (`ESP32-S3FN8`):** `512 KB` internal SRAM (`320 KB` static DRAM pool, `~264 KB` free internal heap at runtime), `8 MB` Flash, **`0 MB` PSRAM** on the base board.
- **FPGA (`SLG47910`):** `560 SLG_LUT` + `560 SLG_LUTL`, `4 KiB` Block SRAM (`8 × SLG_BRAM`), `640 B` distributed LUTRAM (`40 × RBB6M`), `0` DSPs.
- **Capacity:** **9 qubits** resident inside FPGA BRAM (`2 KiB`), **12 qubits** tiled via MCU SRAM today. See [docs/PROJECT_GUIDE.md](docs/PROJECT_GUIDE.md) for measured limits. The optional 15-qubit build has only been compile-tested.

---

## Repository Layout
- `scripts/flash.sh` — One-command LittleFS + firmware flasher for Shrike-Fi
- `common/` — Shared binary protocol, micro-op ISA, and constants (`sqc_protocol.h`)
- `ref/` — Bit-exact C++17 reference/target libraries (`Q2.14`, FIPS 203 `ML-KEM-{512,768,1024}`, Keccak, FIPS 205 `SLH-DSA-SHA2-128f`)
- `fpga/` — `SLG47910` Verilog RTL (`quantum/`, `mlkem/`, `common/`), testbenches, and `shrike_fi.pcf`
- `firmware/` — PlatformIO `ESP32-S3` firmware (`ShrikeFiFPGA` dynamic SPI loader) + prebuilt `data/fpga/*.bin`
- `host/` — Python COBS+CRC16 library, CLI (`sqc_cli.py`), tests, and **SQC-1 Studio** (`studio_server.py` + `studio/index.html`)
- `docs/` — guides, current protocol, historical proposal, tests and benchmark samples
- `site/` — source for the static site generated by `make site`

---

## Optional: Tests & Rebuilding FPGA Bitstreams
```bash
# C++17, gzip, Node.js 22 and Python. Includes 197 public NIST ACVP cases.
make test

# Simulate all Verilog RTL testbenches locally (requires iverilog & yosys)
make sim-local

# Rebuild the report and static site from recorded data
make report site

# Rebuild sqc_quantum.bin and sqc_mlkem.bin (requires forgefpga-flow)
make setup-fpga
make bitstreams
```

---

## Troubleshooting
- **Port busy error when flashing:** Stop `python3 host/studio_server.py` (or any serial monitor) holding the USB port, then re-run `./scripts/flash.sh`.
- **No port detected:** Confirm your USB cable carries data (not charge-only). On macOS the board typically appears as `/dev/cu.usbserial-*`; on Linux as `/dev/ttyUSB*` or `/dev/ttyACM*`.
- **Flash size:** `ESP32-S3FN8` ships with `8 MB` on-package Flash; check `firmware/platformio.ini` if you ever change partition tables.
