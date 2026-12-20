# SQC-1 — Soft Quantum Computer & PQC Lab
## Hardware / Software Engineering & Implementation Specification (v0.4)

**Target Board:** Vicharak Shrike-Fi (`ESP32-S3FN8` + Renesas ForgeFPGA `SLG47910`)  
**Toolchain Foundation:** `ANKITRA-J/open-shrike` (`Project-Inkwell/forgefpga-flow`) + PlatformIO / ESP-IDF + Rust/Tauri  
**Status** · Archived engineering proposal from 04 December 2026

> The sections below preserve the original design. The shipped system uses a 20 MHz single-bank quantum engine, a 12.24 MHz NTT image, 9 resident or 12 tiled qubits, and a Python and browser interface. The 40 MHz targets, dual banks, gate queue, expanded image set and Rust/Tauri client were proposals. Use the [current protocol](PROTOCOL.md), [architecture](PROJECT_GUIDE.md) and [test procedure](TESTING.md) for the running system.

> **Project Identity & Scope:** SQC-1 is a classical, FPGA-accelerated quantum-state simulator and post-quantum cryptography (PQC) learning laboratory. It models pure quantum amplitudes, interference, entanglement, and measurement mathematically on real FPGA logic without implying physical qubits or enterprise cryptographic certification.

---

## Table of Contents
1. [System Architecture & Core Design Decisions](#1-system-architecture--core-design-decisions)
2. [Verified Hardware Baseline & `open-shrike` Integration](#2-verified-hardware-baseline--open-shrike-integration)
3. [FPGA Quantum Engine (`sqc_quantum.bin`) — Exact LUT, BRAM & Q2.14 Spec](#3-fpga-quantum-engine-sqc_quantumbin--exact-lut-bram--q214-spec)
4. [ESP32-S3 ↔ FPGA SPI Link & Host Wire Protocol](#4-esp32-s3--fpga-spi-link--host-wire-protocol)
5. [Detailed PQC Implementation (`sqc_mlkem.bin`, `sqc_mldsa.bin`, `SLH-DSA`)](#5-detailed-pqc-implementation-sqc_mlkembin-sqc_mldsabin-slh-dsa)
6. [Quantum Experiment Catalogue, Photon Lab & Algorithms](#6-quantum-experiment-catalogue-photon-lab--algorithms)
7. [SQC Studio Companion Application](#7-sqc-studio-companion-application)
8. [Verification Plan & Vertical-Slice Build Roadmap](#8-verification-plan--vertical-slice-build-roadmap)

---

## 1. System Architecture & Core Design Decisions

```
┌───────────────────────────┐      USB CDC / Wi-Fi      ┌──────────────────────────────┐     4-wire SPI (8 MHz)     ┌────────────────────────────────┐
│   SQC Studio (Desktop)    │ ◄───────────────────────► │    ESP32-S3FN8 (240 MHz)     │ ◄────────────────────────► │  Renesas SLG47910 (40 MHz PLL) │
│  • Rust core + TypeScript │   Binary Packet Protocol  │  • LittleFS FPGA bitstreams  │  • Bitstream load (Boot/   │  • Image A: sqc_quantum.bin    │
│  • Circuit / Photon UI    │     + CRC-16 + Mode Tag   │  • Full state (>9q) & shots  │    Hot-swap in ~30–300 ms) │    (Clifford+T Q2.14 + 4KiB)   │
│  • Bloch / State / PQC    │                           │  • Keccak / SHA3 / FO PQC    │  • Burst opcodes & tiles   │  • Image B: sqc_mlkem.bin      │
│  • Golden SW Reference    │                           │  • Hardware cycle telemetry  │    (0x4A Ready / 0x4B Busy) │    (q=3329 NTT + BaseMulAcc)   │
└───────────────────────────┘                           └──────────────────────────────┘                            └────────────────────────────────┘
```

### Key Architectural Upgrades Over Concept Drafts (v0.1–v0.3)
1. **Dynamic Bitstream Personality Switching (Not One Bloated Bitstream):**
   Shrike-Fi configures the SLG47910 SRAM at runtime from the ESP32-S3 over SPI using a `46,408`-byte bitstream (`bitstream_spi.bin`). Instead of cramming quantum gates and modular lattice arithmetic into `1,120` LUTs together, the ESP32-S3 stores separate FPGA images in LittleFS (`/fpga/sqc_quantum.bin`, `/fpga/sqc_mlkem.bin`, `/fpga/sqc_mldsa.bin`) and hot-swaps them on mode change.
2. **FPGA-Resident Quantum Mode (2–9 Qubits) Before Tiled Mode (10+ Qubits):**
   Shrike-Fi connects ESP32-S3 to the FPGA via 1-bit SPI. Streaming amplitudes back and forth on every single gate makes SPI slower than the math. Because $2^9 = 512$ Q2.14 complex amplitudes take **$2\text{ KiB}$** (half of the SLG47910's $4\text{ KiB}$ BRAM), **all 2–9 qubit circuits run completely inside FPGA BRAM** from a compact uploaded micro-op list. Tiled ESP32↔FPGA streaming activates only at 10+ qubits.
3. **Multiplier-Free Datapaths (Respecting Zero DSP Blocks):**
   The SLG47910 has **no hardware DSP multipliers**. Both FPGA engines eliminate general parallel multipliers:
   * **Quantum (`sqc_quantum.bin`)**: Uses a single time-shared Canonical Signed Digit (CSD) shift-add pipeline for $1/\sqrt{2}$, covering the full Clifford+T gate set.
   * **ML-KEM (`sqc_mlkem.bin`)**: Uses a 12-cycle MSB-first bit-serial interleaved modular multiplier mod $3329$ plus a single-cycle `÷2 mod 3329` trick in `INTT`.
4. **40 MHz PLL Clocking for BRAM Timing Closure:**
   `forgefpga-flow` times `SLG_BRAM` reads at **$22.6\text{ ns}$ ($45\text{ MHz}$ ceiling)** in both corners, while the on-chip oscillator (`W0`) runs at $50\text{ MHz}$. The FPGA fabric uses `SLG_PLL` at **$40\text{ MHz}$** so BRAM reads close timing cleanly.

---

## 2. Verified Hardware Baseline & `open-shrike` Integration

### 2.1 Shrike-Fi Resource & Pinout Baseline

| Component | Verified Baseline Specification | Engineering Implication |
| :--- | :--- | :--- |
| **MCU** | `ESP32-S3FN8` (Dual-core Xtensa LX7 @ $240\text{ MHz}$), Wi-Fi 4 + BLE 5 | Runs circuit/PQC runtime, Keccak/SHA3, RNG shot sampling, USB CDC & Wi-Fi. |
| **MCU SRAM / PSRAM** | `512 KB` total internal SRAM (`320 KB` static DRAM pool; `~264 KB` free internal heap at runtime); `0 MB` PSRAM on this board (optional up to `8 MB` QSPI PSRAM add-on on variants) | Verified via `esptool` & `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`. Keep quantum state $\le 64\text{ KiB}$ (`14` qubits) in internal SRAM on base Shrike-Fi. |
| **MCU Flash** | `8 MB` on-package QSPI Flash (`ESP32-S3FN8`, verified via `esptool`) | Ample space for firmware + multiple `46,408`-byte FPGA bitstreams in LittleFS. |
| **FPGA Fabric** | Renesas ForgeFPGA `SLG47910` (`nextpnr-himbaechel`): **`560 SLG_LUT` (6-LUT) + `560 SLG_LUTL` (paired 5-LUT halves = `1,120` half-LUTs)**, `1,120` DFFs, **0 DSPs** | Keep each personality under `560 SLG_LUT` (`<= ~85%`) for clean placement & routing. |
| **FPGA BRAM** | `8 × SLG_BRAM` slices (`BRAM0..7`), each `512 × 8` (**`4 KiB` / `32 kb` Block SRAM total**) in N (`0..3`) & S (`4..7`) banks | Read latency $22.6\text{ ns}$ ($45\text{ MHz}$ max). **`init none` in `forgefpga-flow`** (must initialize over SPI). |
| **FPGA LUTRAM** | `40 × RBB6M` memory sites (`RAM32X1S`..`RAM64X1D`, `RAM32M`, `SRL16E`, `SRLC32E`, **`640 B` / `5 kb` Distributed SRAM total**) | Supports initial values (`init no_undef`); ideal for small register files and SPI staging. |
| **FPGA Clocks** | `50 MHz` oscillator (`W0`), `SLG_PLL` (VCO $500$–$2000\text{ MHz}$), 2 clock networks (`W0/W1/N0/N1`) | Actual synthesized clocks: **`20.00 MHz`** (`sqc_quantum.bin`, `20.51 MHz` worst Fmax) & **`12.24 MHz`** (`sqc_mlkem.bin`, `13.22 MHz` worst Fmax). |

#### ESP32-S3 ↔ SLG47910 Interconnect (Shrike-Fi)
*(Cross-checked against `vicharak-in/shrike/docs/shrike_pinouts.md`, `vicharak-in/shrike_arduino/src/Shrike.h`, and Zephyr `shrike_fi`.)*

| Function | ESP32-S3 GPIO | SLG47910 Pin | Usage |
| :--- | :--- | :--- | :--- |
| **FPGA Enable (`nSLEEP`)** | `GPIO 9` | `EN` | Hold HIGH during reload so BRAM is not cleared (`ShrikeFPGA.h` note). |
| **FPGA Power/Reset (`nRST`)** | `GPIO 8` | `PWR` | Pulsed LOW→HIGH during bitstream load sequence. |
| **SPI Chip Select (`SS`)** | `GPIO 10` | `GPIO4` | Active-LOW framing for bitstream load & runtime SPI transactions. |
| **SPI MOSI** | `GPIO 11` | `GPIO5` | ESP32 → FPGA bitstream and commands/data. |
| **SPI SCLK** | `GPIO 12` | `GPIO3` | `1.6–8 MHz` during bitstream load; `8 MHz` runtime (oversampled at $40\text{ MHz}$). |
| **SPI MISO / CONFIG** | `GPIO 13` | `GPIO6` | FPGA → ESP32 status (`0x4A`/`0x4B`) and readback data. |
| **User LEDs** | `GPIO 21` | `GPIO16` | Heartbeat / busy / error indicators. |

> **Hardware Check Note:** Vicharak's older `PLATFORM_AGNOSTIC_FIRMWARE_GUIDE.md` lists `EN=5, PWR=4`, which conflicts with `shrike_pinouts.md`, `Shrike.h`, and Zephyr (`EN=9, PWR=8`). Confirm `GPIO8/GPIO9` on your board during Slice 0 bring-up. Also note Shrike-Fi does **not** expose FPGA `GPIO17/18` to the MCU like Shrike-Lite does—runtime communication uses the 4-pin SPI link (`GPIO3..6`).

### 2.2 How `ANKITRA-J/open-shrike` Fits Into This Project

`ANKITRA-J/open-shrike` (an identical fork of `Project-Inkwell/open-shrike`) provides the **FPGA build and simulation backbone**, while its RP2040 MCU folder is replaced for ESP32-S3:

* **Keep & Submodule:** `forgefpga-flow/` (open-source Yosys + `nextpnr` + `bitgen` + `iverilog`/GHDL/Surfer simulation flow).
* **Reuse Pattern:** `fpga/reference.pcf` (SLG47910 pin/clock/BRAM syntax) and `fpga/examples/jtag/jtag.v` (3-FF synchronizers on `spi_sck` & `spi_cs`, Mode 0 MSB-first sampling, `0x4A` ready / `0x4B` busy byte protocol).
* **Replace:** `mcu/` (`platformio.ini` targeting RP2040 `pico`) → replace with an ESP32-S3 PlatformIO / ESP-IDF project adapting `ShrikeFlash` from `vicharak-in/shrike_arduino` (`HSPI` on `12/13/11/10`, `EN=9`, `PWR=8`).

---

## 3. FPGA Quantum Engine (`sqc_quantum.bin`) — Exact LUT, BRAM & Q2.14 Spec

### 3.1 BRAM & Distributed RAM Allocation (Physical Slice Map)

Each complex amplitude is stored as **32 bits (`{re[15:0], im[15:0]}` = 4 bytes)**. All 8 `SLG_BRAM` slices (`512 × 8` each) are combined into two independent `512 × 32-bit` ping-pong banks:

| Memory Resource | Physical Mapping | Logical Shape | Capacity | Role |
| :--- | :--- | :--- | :--- | :--- |
| **State Bank A** | `BRAM0..BRAM3` (North `BRAM_N_*`) | `512 × 32-bit` | `2,048 B` | Holds active state vector (`0..511`, up to **9 qubits**) or input tile. `BRAM0..1` = `re[15:0]`, `BRAM2..3` = `im[15:0]`. |
| **State Bank B** | `BRAM4..BRAM7` (South `BRAM_S_*`) | `512 × 32-bit` | `2,048 B` | Ping-pong destination bank. Reads `(a0, a1)` from active bank, writes `(a0', a1')` to opposite bank, then toggles `bank_sel`. |
| **Micro-Op Queue** | `~12 RBB6M` LUTRAM sites | `64 × 24-bit` | `192 B` | Stores up to 64 compiled gate instructions inside FPGA so multi-gate circuits execute without SPI round-trips. |
| **SPI Staging FIFO** | `~4 RBB6M` LUTRAM sites | `32 × 8-bit` | `32 B` | Buffers incoming/outgoing SPI payload bytes across clock edges. |

* **Why Ping-Pong (`A ↔ B`) Beats In-Place Single-Bank:**
  In `X`, `CNOT`, `SWAP`, and `H`, reading from Bank A while writing to Bank B avoids read-after-write hazards and keeps the address state machine simple. For gates that leave some basis pairs untouched (`Z`, `S`, `T`, or controlled gates where control bits are `0`), the sequencer simply copies `a0 → a0`, `a1 → a1` (or skips copying if an in-place flag is preferred—ping-pong copy keeps every layer uniform at $2^{n-1}$ pairs!).
* **Cycle Time per Gate (Mode A, FPGA-Resident):**
  At 4 cycles per amplitude pair (`2` read cycles + `2` write cycles pipelined over the 4-cycle CSD lane):
  * **4 qubits** (`8` pairs): `32` cycles = **$0.8\ \mu\text{s}$** @ $40\text{ MHz}$
  * **6 qubits** (`32` pairs): `128` cycles = **$3.2\ \mu\text{s}$**
  * **9 qubits** (`256` pairs): `1,024` cycles = **$25.6\ \mu\text{s}$**

### 3.2 Execution Modes: Resident vs. Tiled Streaming

| Mode | Qubit Range | State Storage | Execution Loop |
| :--- | :--- | :--- | :--- |
| **Mode A (`FPGA_RESIDENT`)** | **1–9 qubits** (`2..512` amps, $\le 2\text{ KiB}$) | Inside FPGA `BRAM0..7` | ESP32 initializes `|0..0>` (or uploads initial state), sends up to 64 gate micro-ops once, asserts `RUN_CIRCUIT`, waits for `READY`, and reads final state vector back over SPI. |
| **Mode B (`FPGA_TILED`)** | **10–14 qubits** (`1,024..16,384` amps, `4..64 KiB`) | ESP32-S3 SRAM | For target qubit $t < 9$: ESP32 streams contiguous `512`-amp (`2 KiB`) tiles into FPGA, executes consecutive gates on $t < 9$ locally, and reads tile back. For $t \ge 9$: ESP32 pairs amplitudes at stride $2^t$ into two `256`-amp halves of a `512`-amp tile (`[0..255]` = bit $t=0$, `[256..511]` = bit $t=1$), executes FPGA kernel with `eff_target = 8`, and scatters back to SRAM. |

### 3.3 Fixed-Point Format (`Q2.14`) & Overflow Rules

* **Storage Format:** Signed 16-bit `Q2.14` (`1` sign bit, `1` integer bit, `14` fractional bits; scale $S = 2^{14} = 16384$).
  * Exact range: `[-2.000000, +1.999939]` (`-32768` to `+32767`).
  * `+1.0` = `16384` (`0x4000`) — exact, zero initial error.
  * `-1.0` = `-16384` (`0xC000`) — exact.
  * $1/\sqrt{2}$ = `11585` (`0x2D41` = `0.707092285`, relative error $-1.45 \times 10^{-5}$).
* **Intermediate Precision (`Q3.14`, 18-bit signed):**
  In Hadamard ($a' = (a + b)/\sqrt{2}$) or $T$ ($a'_1 = ((x - y) + i(x + y))/\sqrt{2}$), sums such as $1.0 + 1.0 = 2.0$ (`+32768`) exceed signed 16-bit max (`+32767`). Therefore all intermediate sums/differences **must** be **18-bit signed (`Q3.14`, range `[-4.0, +4.0)`)** prior to scaling.
* **Multiplier-Free CSD Scaler (`18-bit × 11585`):**
  Factor $11585$ into Canonical Signed Digit form:
  $$11585 = 2^{14} - 2^{12} - 2^{10} + 2^8 + 2^6 + 2^0$$
  For an 18-bit signed input `v`:
  1. Compute 32-bit signed sum of shifted terms:
     `p = (v <<< 14) - (v <<< 12) - (v <<< 10) + (v <<< 8) + (v <<< 6) + v`
     *(Pipelined across 2 clock cycles using two 3-input adder stages so timing closes easily at $40\text{ MHz}$.)*
  2. **Symmetric Round-to-Nearest** before shifting right by `14`:
     `rounded = (p >= 0) ? ((p + 32'sd8192) >>> 14) : -(((-p) + 32'sd8192) >>> 14)`
     *(Eliminates negative bias drift across deep circuits.)*
  3. **Saturate** to `[-32768, +32767]` and latch `status_overflow = 1` if clamped.
* **Measured Python Reference Check:**
  Running `H → T → T → T → T → H` on $|0\rangle$ in this exact Q2.14 arithmetic yields `a0 = (0.00000, 0.00000)`, `a1 = (0.99994, 0.00000)`, `P(|1⟩) = 0.999878`; running `100` consecutive `H` gates stabilizes at norm `0.999756`.

### 3.4 Complete Clifford+T Gate Matrix Mapping

Given amplitude pair $a_0 = x_0 + i y_0$ (target bit = `0`) and $a_1 = x_1 + i y_1$ (target bit = `1`), when `(index & ctrl_mask) == ctrl_mask` (with `ctrl_mask = 0` for uncontrolled gates):

| Opcode | Gate | Output $a_0'$ (`re, im`) | Output $a_1'$ (`re, im`) | Hardware Path |
| :--- | :--- | :--- | :--- | :--- |
| `0x0` | `NOP / COPY` | `(x0, y0)` | `(x1, y1)` | Bypass |
| `0x1` | `X / CNOT / CCNOT` | `(x1, y1)` | `(x0, y0)` | Swap pair |
| `0x2` | `Y / CY` | `(y1, -x1)` | `(-y0, x0)` | Swap + negate |
| `0x3` | `Z / CZ` | `(x0, y0)` | `(-x1, -y1)` | Negate `a1` |
| `0x4` | `H / CH` | `CSD(x0+x1), CSD(y0+y1)` | `CSD(x0-x1), CSD(y0-y1)` | 18-bit Add/Sub + 4-cyc CSD |
| `0x5` | `S / CS` | `(x0, y0)` | `(-y1, x1)` | Swap `re/im` + neg on `a1` |
| `0x6` | `S†` | `(x0, y0)` | `(y1, -x1)` | Swap `re/im` + neg on `a1` |
| `0x7` | `T / CT` | `(x0, y0)` | `CSD(x1-y1), CSD(x1+y1)` | 18-bit Add/Sub + 2-cyc CSD |
| `0x8` | `T†` | `(x0, y0)` | `CSD(x1+y1), CSD(y1-x1)` | 18-bit Add/Sub + 2-cyc CSD |
| `0x9` | `SWAP` | Handled by address swap on `q_a != q_b` (`if bit[q_a] != bit[q_b] swap`) | Address-pair swap |
| `0xA` | `INIT_ZERO` | Sets `addr 0 = (0x4000, 0x0000)`, all other `1..2^N-1 = 0` | Clear FSM |

**24-bit Micro-Op Encoding (stored in `RBB6M` queue):**
```
[23:20] opcode (4b) | [19:16] target_q (4b, 0..8) | [15:12] swap_q2 (4b) | [11:3] ctrl_mask (9b) | [2:0] flags
```

* **Arbitrary Rotations (`Rx(θ), Ry(θ), Rz(θ)`):**
  1. **Default:** Decompose on host (SQC Studio) into `Rz` + `H`/`S`/`T` Clifford+T approximation (Solovay-Kitaev / gridsynth-style) or run in `ESP32_SW` (`float` / `Q1.30`) when teaching continuous Bloch-sphere sliders.
  2. **Optional Upgrade (`sqc_cordic.bin`):** Dedicated FPGA bitstream swapping the `190`-LUT CSD block for a 16-iteration shift-add rotation **CORDIC** engine if hardware arbitrary-angle gates are desired.

### 3.5 Pre-Synthesis Resource Budget (`sqc_quantum.bin`)

*(Engineering estimate for SLG47910; exact numbers must be recorded from `forgefpga-flow` / `nextpnr` reports after Slice 2 synthesis.)*

| RTL Module | Est. LUT6 | Est. DFF | Description |
| :--- | :---: | :---: | :--- |
| `clk_pll_rst` | ~20 | ~20 | `SLG_PLL` ($50 \rightarrow 40\text{ MHz}$) + lock/reset sync |
| `spi_slave` | ~110 | ~75 | 3-FF `SCK`/`CS` sync, command/burst byte parser, `RBB6M` FIFO |
| `uop_queue` | ~60 | ~40 | `64 × 24-bit` `RBB6M` program store + PC |
| `pair_sequencer` | ~140 | ~95 | Generates `(idx0, idx1)` for `n = 1..9` + `ctrl_mask` & `SWAP` test |
| `clifford_alu` | ~130 | ~80 | 18-bit `Q3.14` add/sub, swap, negate, `a0/a1` muxes |
| `csd_inv_sqrt2` | ~160 | ~110 | 2-stage pipelined CSD (`11585`), symmetric round, saturate |
| `bram_ctrl_telemetry` | ~90 | ~65 | `BRAM0..3` ↔ `BRAM4..7` ping-pong muxes, 32-bit cycle counter, overflow flag |
| **Total Estimated** | **~710 / 1,120 (63%)** | **~485 / 1,120 (43%)** | **~410 LUTs reserve** for `nextpnr` routing & timing margin |

---

## 4. ESP32-S3 ↔ FPGA SPI Link & Host Wire Protocol

### 4.1 ESP32-S3 ↔ FPGA SPI Protocol (`8 MHz`, Mode 0, MSB-First)

Because the FPGA runs at $40\text{ MHz}$ and samples `spi_sck` with a 3-FF synchronizer (avoiding fragile dual-clock routing), keep `SPI_SCK <= 8 MHz` (`40 MHz / 5`). Every SPI transaction starts with CS falling and returns a 2-byte status header while shifting out the command:

* **Byte 0 (MISO during Command Byte):** `0x4A` = FPGA Ready, `0x4B` = FPGA Busy (ESP32 backs off / polls), `0x51` = `sqc_quantum.bin` ID, `0x50` = `sqc_mlkem.bin` ID.
* **Quantum FPGA Opcodes:**
  * `0x01` `Q_GET_INFO` → returns `[magic, build_ver, flags, cycle_count[31:0]]`
  * `0x02` `Q_SET_CONFIG(n_qubits, bank_active)`
  * `0x03` `Q_WRITE_STATE(start_idx, count, data...)` → streams `4 × count` bytes into active BRAM bank
  * `0x04` `Q_READ_STATE(start_idx, count)` → streams `4 × count` bytes out of active BRAM bank
  * `0x05` `Q_LOAD_UOPS(count, uop[23:0]...)` → writes micro-ops to `RBB6M` queue
  * `0x06` `Q_EXEC(flags)` → runs `INIT_ZERO` (if flagged) + all queued micro-ops, latches `cycle_count`
  * `0x07` `Q_CLEAR_ERR` → clears sticky arithmetic overflow flag

### 4.2 Host (SQC Studio) ↔ ESP32-S3 Binary Serial / Wi-Fi Protocol

Use **COBS-framed** (or SLIP-framed) binary packets over USB CDC (`921600` bps or native USB Serial/JTAG) so framing never breaks on raw binary payloads:

```
┌────────┬─────────┬──────────┬─────────┬──────────────┬─────────────────┬────────────┐
│ MAGIC  │ VERSION │ SEQ (u8) │ OP (u8) │ LEN (u16 LE) │ PAYLOAD (0..4K) │ CRC16-CCITT│
│ 0x5351 │  0x01   │  0..255  │ opcode  │  byte count  │   structured    │   (u16 LE) │
└────────┴─────────┴──────────┴─────────┴──────────────┴─────────────────┴────────────┘
```

* **Core Opcodes:**
  * `0x10` `DEV_HELLO` → board info, firmware version, active FPGA personality (`NONE` / `QUANTUM` / `MLKEM` / `MLDSA`), free SRAM.
  * `0x11` `DEV_LOAD_FPGA(personality_id)` → triggers ESP32 `ShrikeFlash` from LittleFS (`/fpga/*.bin`) + uploads twiddle ROM if PQC.
  * `0x20` `Q_RUN_CIRCUIT(backend_mode, n_qubits, n_shots, prng_seed, uop_stream)` → executes on `FPGA_RESIDENT`, `FPGA_TILED`, or `ESP32_SW` (strictly honoring `backend_mode`; returns error instead of silent fallback if FPGA fails).
  * `0x21` `Q_READ_RESULTS` → returns `backend_used`, `fpga_cycles`, `spi_us`, `esp_us`, `overflow_flag`, `state_norm_q2_28`, `amplitudes[]`, and `shot_counts[]`.
  * `0x30..0x3F` `PQC_*` → `PQC_MLKEM_NTT`, `PQC_MLKEM_KEYGEN`, `PQC_MLKEM_ENCAPS`, `PQC_MLKEM_DECAPS`, `PQC_DUMP_TRACE`, `PQC_BENCH`.

---

## 5. Detailed PQC Implementation (`sqc_mlkem.bin`, `sqc_mldsa.bin`, `SLH-DSA`)

This module is designed for hands-on learning and real NIST test-vector compatibility—skipping enterprise/FIPS-140 compliance overhead while verifying every step bit-for-bit against NIST ACVP Known-Answer Tests (KATs).

### 5.1 ML-KEM (FIPS 203) Architecture Split

| Layer | Where It Runs | Exact Operations | Why Here |
| :--- | :--- | :--- | :--- |
| **Symmetric & Sampling** | ESP32-S3 (`240 MHz`) | `SHA3-256`, `SHA3-512`, `SHAKE128`, `SHAKE256` (`Keccak-f[1600]`), `SampleNTT`, `SamplePolyCBD` ($\eta_1, \eta_2$) | `Keccak-f[1600]` state is `1,600` bits—exceeds SLG47910's `1,120` DFFs. |
| **Encoding & FO Transform** | ESP32-S3 | `ByteEncode_d` / `ByteDecode_d`, `Compress_d` / `Decompress_d`, `K-PKE` + `ML-KEM.{KeyGen, Encaps, Decaps}` | Handles variable-length `800`–`3,168 B` keys and implicit-rejection hash cleanly in SRAM. |
| **Polynomial Ring Math** | ForgeFPGA (`sqc_mlkem.bin`) | `NTT` (7 layers), `INTT` (7 layers), `BaseCaseMultiply` + vector accumulate (`q = 3329, n = 256`) | Pure structured modular arithmetic over `256 × 12-bit` coefficients fits cleanly in BRAM. |

### 5.2 ML-KEM FPGA Core (`sqc_mlkem.bin`) — Exact RTL Design

#### Ring Parameters & FIPS 203 Polynomial Arithmetic
* Ring: $R_q = \mathbb{Z}_{3329}[X] / (X^{256} + 1)$, primitive 256th root $\zeta = 17$, coefficients in $[0, 3328]$ (`12-bit` unsigned, stored in 16-bit BRAM words).
* **7-Stage NTT (Not 8):** Because $3329 \equiv 1 \pmod{256}$ (and not $\bmod 512$), $X^{256}+1$ splits into **128 degree-2 factors** $X^2 - \gamma_i$, where $\gamma_i = 17^{2\,\text{BitRev}_7(i) + 1} \bmod 3329$.

#### Modular Arithmetic Units (0 DSPs)
1. **12-bit Modular Adder / Subtractor (~45 LUTs):**
   * `mod_add(a, b)`: `s = a + b` (13-bit); return `(s >= 3329) ? (s - 3329) : s`.
   * `mod_sub(a, b)`: `d = a - b` (13-bit signed); return `d[12] ? (d + 3329) : d`.
2. **12-Cycle Bit-Serial Interleaved Modular Multiplier (~115 LUTs):**
   Computes `(a * b) mod 3329` without a 24-bit intermediate or Barrett/Montgomery tables:
   * On `start`: load `acc = 0`, `b_shift = b`, `cnt = 12`.
   * Each cycle:
     1. `acc2 = {acc[11:0], 1'b0}`; if `acc2 >= 3329`, `acc2_red = acc2 - 3329`, else `acc2_red = acc2`.
     2. `acc_add = b_shift[11] ? (acc2_red + a) : acc2_red`.
     3. `acc <= (acc_add >= 3329) ? (acc_add - 3329) : acc_add`; `b_shift <= {b_shift[10:0], 1'b0}`.
   * Done in **12 clocks**. *(Optional speed upgrade later: K-RED using $3329 = 13 \cdot 2^8 + 1$ cuts multiplication latency roughly in half if LUT budget allows.)*
3. **1-Cycle `÷2 mod 3329` Trick for `INTT`:**
   Because $2^{-1} \bmod 3329 = 1665$:
   `div2(x) = x[0] ? ((x >> 1) + 12'd1665) : (x >> 1)` (input $x < 3329$, result automatically $< 3329$!).
   Folding `div2` into **every** Gentleman-Sande butterfly across the 7 layers divides the entire polynomial by $2^7 = 128 \bmod 3329$ automatically—**completely eliminating the 8th pass (`× 3303`)**!

#### Butterfly Datapath & Performance
* **Forward `NTT` Butterfly (Cooley-Tukey):**
  Reads `u = poly[j]`, `v = poly[j + len]`, `z = zetas[k]`. Computes `t = mod_mul(z, v)` (12 cyc) → writes `poly[j] = mod_add(u, t)` and `poly[j + len] = mod_sub(u, t)`.
* **Inverse `INTT` Butterfly (Gentleman-Sande):**
  Reads `u = poly[j]`, `v = poly[j + len]`, `z = zetas[k]`. Computes `sum = mod_add(u, v)`, `diff = mod_sub(v, u)` → writes `poly[j] = div2(sum)` and starts `t = mod_mul(z, diff)` → writes `poly[j + len] = div2(t)`.
* **`BaseCaseMultiply + Accumulate` (`MultiplyNTTs`):**
  For $i = 0 \dots 127$, reads `(a0, a1)` from `Poly F`, `(b0, b1)` from `Poly G`, `g = gammas[i]`, and updates `Acc`:
  * `c0 = mod_add(mod_mul(a0, b0), mod_mul(mod_mul(a1, b1), g))` → `Acc[2i] = mod_add(Acc[2i], c0)`
  * `c1 = mod_add(mod_mul(a0, b1), mod_mul(a1, b0))` → `Acc[2i+1] = mod_add(Acc[2i+1], c1)`
  *(Note: Notice $\gamma_{2j+1} = 3329 - \gamma_{2j}$ in FIPS 203, verified by script.)*
* **Speed @ $40\text{ MHz}$:**
  $7 \times 128 = 896$ butterflies × `~15` cycles (including BRAM read/write) = `~13,440` cycles = **$336\ \mu\text{s}$ per full 256-coeff NTT** (faster than transferring the 512-byte polynomial over 8 MHz SPI).

#### Exact BRAM Allocation (`sqc_mlkem.bin`)

| Physical Slice | Shape | Contents |
| :--- | :--- | :--- |
| **`BRAM0..BRAM1`** | `512 × 16-bit` | `0..255`: `Poly F` (active NTT/INTT slot); `256..511`: `Poly G` (second operand for `BaseCaseMultiply`). |
| **`BRAM2..BRAM3`** | `512 × 16-bit` | `0..255`: `Acc` (dot-product accumulator $\sum \hat{A}_{i,j}\circ\hat{s}_j$); `256..511`: Scratch / SPI output buffer. |
| **`BRAM4..BRAM5`** | `512 × 16-bit` | `0..127`: FIPS 203 `zetas[k]` (`17^BitRev7(k) mod 3329`); `128..255`: `gammas[i]` (`17^(2*BitRev7(i)+1) mod 3329`). Loaded once by ESP32 over SPI after bitstream boot. |
| **`BRAM6..BRAM7`** | `512 × 16-bit` | Spare / future multi-poly pipeline buffer. |

*(Pre-synthesis estimate: ~580–680 LUT6, ~350–420 DFFs — fits comfortably inside SLG47910's 1,120 LUTs.)*

#### ML-KEM Parameter Sets & ESP32-S3 Memory Footprint
*(All full keys/ciphertexts live in ESP32-S3 SRAM; FPGA only ever holds `Poly F`, `Poly G`, and `Acc`.)*

| Parameter Set | $k$ | $(\eta_1, \eta_2)$ | $(d_u, d_v)$ | `ek` | `dk` | `ct` | Shared Secret | NTT Calls (Encaps) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **ML-KEM-512** | 2 | $(3, 2)$ | $(10, 4)$ | `800 B` | `1,632 B` | `768 B` | `32 B` | `2` NTT (`r`), `3` INTT (`u`, `v`) + `6` BaseMul |
| **ML-KEM-768** | 3 | $(2, 2)$ | $(10, 4)$ | `1,184 B` | `2,400 B` | `1,088 B` | `32 B` | `3` NTT (`r`), `4` INTT (`u`, `v`) + `12` BaseMul |
| **ML-KEM-1024** | 4 | $(2, 2)$ | $(11, 5)$ | `1,568 B` | `3,168 B` | `1,568 B` | `32 B` | `4` NTT (`r`), `5` INTT (`u`, `v`) + `20` BaseMul |

### 5.3 Interactive PQC Learning Experiments (ML-KEM, ML-DSA, SLH-DSA)

1. **ML-KEM Interactive Lab (Phase 1 PQC):**
   * **NTT Stage Stepper:** Visualize polynomial coefficients before NTT, after stage 1..7, and in NTT domain ($\mathbb{Z}_{3329}[X]/(X^2-\gamma_i)$ pairs).
   * **LWE Noise & Decryption Margin Explorer:** Inspect $m' = \text{Decompress}_1(v - \text{INTT}(\hat{s}^T \circ \text{NTT}(u)))$ and plot how close the noisy coefficients sit to the $q/4 = 832$ decision threshold; inject artificial noise until decryption flips a bit!
   * **FO Transform Fault Lab:** Flip 1 bit in ciphertext `c` with Fujisaki-Okamoto re-encryption **ON** (decapsulation silently derives pseudorandom fallback key) vs **OFF** (raw `K-PKE` leaks/corrupts).
   * **Hardware Benchmark:** Compare `ESP32 C++ NTT` cycles vs `SLG47910 FPGA NTT` cycles + SPI transfer time.
2. **ML-DSA (FIPS 204, `sqc_mldsa.bin`) — Phase 2 PQC:**
   * Ring $\mathbb{Z}_q[X]/(X^{256}+1)$ with $q = 8,380,417 = 2^{23} - 2^{13} + 1$ (23-bit coefficients).
   * **BRAM Map:** Combine **3 `SLG_BRAM` slices (`512 × 24-bit`)** per polynomial slot (`768 B` used per 256-coeff poly).
   * **Fast Reduction Identity:** Since $2^{23} \equiv 2^{13} - 1 \pmod q$, reduce 46-bit products via word-serial shift-add rather than division; evaluate `ML-DSA-44/65/87` signing rejection loops (`||z||_inf >= gamma1 - beta`) in ESP32+FPGA.
3. **SLH-DSA (FIPS 205) — Pure ESP32-S3 Contrast Lab:**
   * Implement `SLH-DSA-SHA2-128s` / `128f` using the **ESP32-S3's built-in hardware SHA-256 peripheral** (mbedTLS / `esp_sha`), streaming WOTS+ one-time hash chains, FORS few-time subtrees, and hypertree Merkle paths to SQC Studio to contrast stateless hash-based signatures (tiny keys, larger `~7.8–17 KB` sigs) against lattice signatures.

---

## 6. Quantum Experiment Catalogue, Photon Lab & Algorithms

### 6.1 Quantum Circuits & Error Correction
* **Core Mechanics (1–4 Qubits):** Single-qubit Bloch playground (`X, Y, Z, H, S, T`), `H → H` vs `H → Z → H` interference, Bell pair (`H`, `CNOT`), mid-circuit measurement + renormalization.
* **Noise & QEC (3–5 Qubits):** Stochastic per-shot Pauli bit-flip (`X`) / phase-flip (`Z`) / depolarizing injection; **3-qubit Bit-Flip Code** and **3-qubit Phase-Flip Code** with ancilla syndrome extraction and recovery gates (`CNOT`/`CCNOT`).
* **Protocols:** **Quantum Teleportation** (3 qubits, mid-circuit measurement + classical `X/Z` feedforward), **BB84 QKD** (Eve intercept-resend QBER spike), **CHSH Bell Inequality Explorer** ($S = 2\sqrt{2} \approx 2.828$ vs classical bound $2.0$).

### 6.2 Photon Experiment Laboratory (Simulated Optical Mode Engine)
* **Mach–Zehnder Interferometer:** Maps `|path 0⟩`, `|path 1⟩` directly to a 1-qubit circuit (`H → Rz(φ) → H`, or $BS \cdot P(\varphi) \cdot BS$), sampling clicks at $P(D_0)=\cos^2(\varphi/2)$, $P(D_1)=\sin^2(\varphi/2)$ with live phase slider.
* **Photon Polarization:** $|H\rangle / |V\rangle$ computational basis, $|D\rangle / |A\rangle$ ($H$ basis), $|R\rangle / |L\rangle$ ($S \cdot H$ circular basis), interactive Malus's Law polarizers & waveplates.
* **Double-Slit Screen:** Discrete screen-bin interference distribution (`N` screen bins computed via two-path phase difference $\Delta\phi(x)$) accumulating single simulated detection dots into interference fringes.

### 6.3 Quantum Algorithms (4–9 Qubits FPGA-Resident)
* **Deutsch–Jozsa** & **Bernstein–Vazirani** (phase kickback with `CNOT`/`CZ` oracles, 3–6 qubits).
* **Simon's Algorithm** (4–6 qubits, XOR-mask linear equations solved on host).
* **Grover's Search** (3–6 qubits, diffusion operator `H → X → MCZ → X → H` plotted against classical query probability per iteration).
* **QFT & Phase Estimation** (3–5 qubits; decomposed into `H` + controlled-phase gates / Clifford+T approximation).
* **Toy Shor Period-Finding** ($N = 15$, modular `a^x mod 15` toy circuit, showing period extraction via QFT).
* **Discrete-Time Quantum Walk vs Classical Random Walk** (1D line / cycle graph comparing ballistic $\sigma \propto t$ spread vs diffusive $\sigma \propto \sqrt{t}$).

---

## 7. SQC Studio Companion Application

* **Stack:** **Tauri** desktop shell (**Rust** backend for COBS serial/Wi-Fi transport, golden `f64` reference simulator, ACVP KAT runner, and circuit compiler + **TypeScript / React** frontend with **Three.js** Bloch sphere and **Canvas/SVG** circuit & optical bench).
* **Key Views:**
  1. **Device & Bitstream Bar:** Connection status, Shrike-Fi firmware/FPGA build ID, 1-click FPGA mode toggle (`Quantum` ↔ `ML-KEM` ↔ `Software Ref`), explicit execution badge (`FPGA_RESIDENT` / `FPGA_TILED` / `ESP32_SW` / `HOST_REF`).
  2. **Circuit Builder & State Inspector:** Drag-and-drop gate grid, live complex amplitude bars (magnitude + phase color wheel), state norm monitor (`||ψ||²`), and shot histogram with repeatable PRNG seed.
  3. **Hardware Diff & Profiler:** Side-by-side `FPGA Q2.14` vs `Host f64` max amplitude error ($\Delta_{\max}$), plus stacked bar breakdown of `FPGA Compute µs` vs `SPI Transfer µs` vs `ESP32 Overhead µs`.
  4. **Photon Lab:** Optical bench visualization (beam splitters, phase shifter, polarizers, detector click counters) explicitly tagged `SIMULATED DETECTION`.
  5. **PQC Lab:** ML-KEM 7-stage NTT inspector, LWE noise threshold meter, FO bit-flip tester, and KAT test-vector pass/fail dashboard.

---

## 8. Verification Plan & Vertical-Slice Build Roadmap

### Acceptance Benchmarks
* **Quantum Correctness:** `Init`, `H·H = I`, `H·Z·H = X`, `H·T⁴·H = X`, Bell correlations (`|00⟩, |11⟩` only), QEC syndrome recovery, and randomized 5-qubit Clifford+T circuits matching `f64` host reference within declared Q2.14 tolerance (`< 1e-3` probability error at moderate depth).
* **ML-KEM Correctness:** Bit-exact match of `FPGA NTT`, `FPGA INTT`, `FPGA BASEMUL_ACC`, and full `ML-KEM-{512,768,1024}` against official **NIST FIPS 203 ACVP KAT vectors**.

### Vertical-Slice Development Plan

| Slice | Deliverable | Exit Criteria |
| :--- | :--- | :--- |
| **0 · Toolchain & Link Bring-up** | Submodule `forgefpga-flow`; PlatformIO ESP32-S3 firmware with `ShrikeFlash` (`EN=9, PWR=8, SPI=10..13`); minimal `SLG_PLL` ($40\text{ MHz}$) + SPI echo Verilog bitstream. | ESP32 loads `bitstream_spi.bin` in $< 500\text{ ms}$, reads back FPGA ID `0x4A/0x51`, and echoes test packets cleanly at `8 MHz` SPI. |
| **1 · Golden Models & RTL Sim** | C++/Python bit-exact `Q2.14` & `q=3329` reference models + Icarus Verilog testbenches (`make simulate` + Surfer `.fst`). | `csd_inv_sqrt2`, `clifford_alu`, `pair_sequencer`, and `modmul_3329` pass exhaustive vector sims against golden models. |
| **2 · Quantum FPGA Core (`sqc_quantum.bin`)** | Synthesize `sqc_quantum.bin` via `forgefpga-flow`; verify actual LUT6/DFF/Fmax; integrate Mode A (2–9q) over USB binary protocol. | Real hardware executes `H`, `Z`, `T`, `CNOT`, Bell pair, and 4-qubit Grover on SLG47910; cycles & max amplitude error logged. |
| **3 · Mode B Tiling + SQC Studio** | Add 10–12q ESP32 tiled streaming; build Rust/Tauri SQC Studio (Circuit Builder, Bloch sphere, Photon Lab, Hardware Profiler). | End-to-end guided experiments run visually from SQC Studio with honest backend & timing telemetry. |
| **4 · ML-KEM PQC Lab (`sqc_mlkem.bin`)** | Synthesize `sqc_mlkem.bin`; implement ESP32 `ShrikeFlash` hot-swap + Keccak/CBD/FO; add SQC Studio PQC Lab. | Full `ML-KEM-512/768/1024` passes NIST KAT vectors with FPGA running `NTT`/`INTT`/`BASEMUL_ACC`. |
| **5 · Expansion (`ML-DSA`, `SLH-DSA`, Wi-Fi)** | Build `sqc_mldsa.bin` ($q=8380417$) feasibility + `SLH-DSA-SHA2` (ESP32 HW SHA-256) + Wi-Fi transport. | Dynamic swap between Quantum, ML-KEM, and ML-DSA bitstreams over Wi-Fi or USB. |
