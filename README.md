# SQC-1 — Soft Quantum Computer & PQC Lab (Shrike-Fi)

FPGA-accelerated quantum-state simulator (`sqc_quantum.bin`) and post-quantum cryptography laboratory (`sqc_mlkem.bin` + ESP32-S3 hardware SHA-256 `SLH-DSA-SHA2-128f`) for the **Vicharak Shrike-Fi** (`ESP32-S3FN8` + Renesas ForgeFPGA `SLG47910`).

See [docs/SQC-1_SPEC.md](docs/SQC-1_SPEC.md) for architecture, fixed-point math, BRAM slice map, and wire protocol.

## Layout
- `common/` — Shared binary protocol, micro-op ISA, and constants (`sqc_protocol.h`)
- `ref/` — Bit-exact C++17 golden models (`Q2.14` quantum, `q=3329` ML-KEM NTT, full FIPS 203 `ML-KEM-{512,768,1024}` + Keccak, and FIPS 205 `SLH-DSA-SHA2-128f`) & tests
- `fpga/` — SLG47910 Verilog RTL (`quantum/`, `mlkem/`, `common/`), testbenches, and `shrike_fi.pcf`
- `firmware/` — PlatformIO ESP32-S3 firmware (`ShrikeFiFPGA` dynamic SPI loader, Mode A 1–9q resident + Mode B 10–12q tiled execution, 24-bit cycle telemetry, ML-KEM FPGA offload, SLH-DSA HW SHA-256)
- `host/` — Python COBS+CRC16 protocol library, CLI (`sqc_cli.py`), unit tests, and **SQC Studio** (`studio_server.py` + `studio/index.html`)

## Quick Start
```bash
# 1. Run golden C++ (Q2.14, ML-KEM-512/768/1024, SLH-DSA) & host protocol tests
make test

# 2. Simulate all Verilog RTL testbenches (incl. WRITE_STATE & 24-bit cycle telemetry)
make sim-local

# 3. Synthesize & pack both SLG47910 bitstreams (requires third_party/forgefpga-flow)
make bitstreams

# 4. Upload LittleFS bitstreams & ESP32-S3 firmware
pio run -d firmware -t uploadfs
pio run -d firmware -t upload

# 5. Launch SQC Studio (open http://127.0.0.1:8765)
python3 host/studio_server.py
```

## Target Board — Vicharak Shrike-Fi Memory Map
- **MCU (`ESP32-S3FN8`, 240 MHz dual-core):** `512 KB` internal SRAM (`320 KB` static DRAM pool, `~264 KB` free internal heap reported at runtime), `384 KB` ROM, `8 MB` on-package QSPI Flash, **0 MB PSRAM populated on this board** *(optional up to 8 MB QSPI PSRAM on Shrike-Fi variants)*.
- **FPGA (`Renesas ForgeFPGA SLG47910`):** `560 SLG_LUT` (6-LUT) + `560 SLG_LUTL` (shared-input 5-LUT halves = `1,120` half-LUTs), `1,120` DFFs, `0` DSPs, **`4 KiB` (`32 kb`) Block SRAM (`8 × SLG_BRAM`, 512×8 each)**, and **`640 B` (`5 kb`) Distributed LUTRAM (`40 × RBB6M`)**.

## Implemented Hardware Metrics (SLG47910)
- **`sqc_quantum.bin`** (`20.00 MHz` PLL, `SPI_Q_WRITE_STATE` + 24-bit `cyc_cnt`): `478/560 SLG_LUT (85%)`, `102/560 SLG_LUTL (18%)`, `16/40 SLG_RAM (40%)`, `4 SLG_BRAM`, `20.51 MHz` worst-case / `29.55 MHz` typical Fmax.
- **`sqc_mlkem.bin`** (`12.24 MHz` PLL, 256-coeff NTT/INTT): `443/560 SLG_LUT (79%)`, `94/560 SLG_LUTL (16%)`, `0/40 SLG_RAM`, `2 SLG_BRAM`, `13.22 MHz` worst-case / `19.72 MHz` typical Fmax.

## SQC-1 Studio (`http://127.0.0.1:8765`)
- **Guide Mode (`? Guide Mode`):** Interactive 14-step spotlight walkthrough pointing to every control across Quantum Computer, Optical Bench, Wire Trace, and PQC Lab with plain-English explanations.
- **Quantum Computer (1–12q):** Interactive click-to-place wire composer (`H, X, Y, Z, S, S†, T, T†, CNOT, CZ, SWAP, • Ctrl, Erase`), gate-by-gate stepping (`Step ▶`), presets (`Bell`, `GHZ-3`, `H·Z·H`, `H·T⁴·H`, `Deutsch–Jozsa`, `Bernstein–Vazirani`, `4q Grover |1011⟩`, `3q QFT`, `5q Bit-Flip QEC`, `10q Tiled GHZ`), draggable 3D Bloch sphere, Raw BRAM `Q2.14` hex view, **`Pulse Board LED`**, **`Verify FPGA vs ESP32`**, live **USB-UART Wire Trace** (no silent fallbacks), and plain-English result analysis.
- **Optical Bench (Simulated):** Mach–Zehnder interferometer, Malus's law polarization, double-slit photon dots, Teleportation, BB84 QKD (Eve QBER), and CHSH Bell inequality explorer.
- **PQC Lab (Real Board Crypto):**
  - **Threat & Standards:** Mosca's Theorem / "Harvest Now, Decrypt Later" calculator, Shor vs Grover table, and NIST 2024–2026 standards (`ML-KEM`, `ML-DSA`, `SLH-DSA`, `HQC`, `FN-DSA`).
  - **Hybrid TLS (`X25519 + ML-KEM-768`):** Live RFC 7748 Curve25519 + SLG47910 FPGA `ML-KEM` handshake with interactive Quantum Eve & lattice-bug toggles.
  - **ML-KEM (FIPS 203):** Live `ML-KEM-{512,768,1024}` FPGA vs ESP32 SW comparison, FO bit-flip fault tester, LWE noise margin (`q/4 = 832`), and 7-stage NTT layer stepper.
  - **SLH-DSA (FIPS 205):** Live `SLH-DSA-SHA2-128f` using ESP32-S3 hardware SHA-256 (`esp_sha`), valid/tamper verification, and byte-size comparison.
