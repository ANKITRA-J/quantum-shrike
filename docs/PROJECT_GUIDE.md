# SQC-1 Project Guide — Architecture, Memory Limits, Graphs & All Labs

This guide gives the complete visual and conceptual picture of **SQC-1** on the **Vicharak Shrike-Fi** (`ESP32-S3FN8` + Renesas ForgeFPGA `SLG47910`): system architecture, FPGA internals, memory limits, qubit scaling graphs, execution traces, and every lab/simulation inside **SQC-1 Studio**.

> **Setup & Flashing:** See [README.md](../README.md) (one-command [`scripts/flash.sh`](../scripts/flash.sh)).  
> See the [current protocol](PROTOCOL.md), [test procedure](TESTING.md) and [technical report](TECHNICAL_REPORT.md). The [original proposal](SQC-1_SPEC.md) records earlier design targets.

## Contents
1. [End-to-End System Architecture](#1-end-to-end-system-architecture)
2. [Dual-Chip Memory Map & Why We Don't Fill 100% RAM](#2-dual-chip-memory-map--why-we-dont-fill-100-ram)
3. [Qubit Scaling Graph & Table](#3-qubit-scaling-graph--table)
4. [FPGA Personalities & Utilization Graphs](#4-fpga-personalities--utilization-graphs)
5. [Execution Flow — Resident (1–9q) vs Tiled (10–12q)](#5-execution-flow--resident-19q-vs-tiled-1012q)
6. [Did We Reach the "Final Force" of the Board?](#6-did-we-reach-the-final-force-of-the-board)
7. [Real Silicon vs Host Simulation Matrix](#7-real-silicon-vs-host-simulation-matrix)
8. [Quantum Computer Lab (All Presets & Tools)](#8-quantum-computer-lab-all-presets--tools)
9. [Optical Bench Lab (Interactive Physics Simulations)](#9-optical-bench-lab-interactive-physics-simulations)
10. [Post-Quantum Cryptography (PQC) Lab & Benchmarks](#10-post-quantum-cryptography-pqc-lab--benchmarks)
11. [Honesty Guarantee — Wire Trace, Verify & Guide Mode](#11-honesty-guarantee--wire-trace-verify--guide-mode)

---

## 1. End-to-End System Architecture

The [hosted Studio](https://quantum-shrike.vercel.app/studio/index.html) uses Web Serial directly from the browser. The local version uses a Python bridge (`host/studio_server.py`). Both speak the same USB-UART protocol to the **Vicharak Shrike-Fi**. Only one client can own the port at a time. The `ESP32-S3FN8` acts as the controller, LittleFS bitstream store, and crypto engine, while dynamically hot-swapping two specialized Verilog personalities onto the `SLG47910` FPGA over 1-bit SPI.

```mermaid
flowchart LR
    subgraph HOST["Host Computer (Browser + Python Bridge)"]
        UI["SQC-1 Studio UI\n(index.html · 3 Modes + Guide)"]
        SRV["studio_server.py\n(REST API · Wire Trace · No Fallbacks)"]
        OPT["Optical Bench & Host Sim\n(MZI · Malus · Slit · BB84 · CHSH · Teleport)"]
        X255["Pure-Python X25519\n(RFC 7748 Curve25519)"]
    end

    subgraph MCU["Vicharak Shrike-Fi — ESP32-S3FN8 (240 MHz Dual-Core)"]
        PROTO["COBS + CRC-16\nPersistent UART Bridge"]
        FS["LittleFS (in 8 MB Flash)\nsqc_quantum.bin (46,408 B)\nsqc_mlkem.bin (46,408 B)"]
        QSW["Quantum Runtime\ng_sw_state (16 KiB · up to 12q)\nESP32_SW & Tiled Mode B"]
        PQC["PQC Engine\nFIPS 203 ML-KEM-512/768/1024\nFIPS 205 SLH-DSA-SHA2-128f"]
        SHA["HW SHA-256 DMA\n(esp_sha)"]
    end

    subgraph FPGA["Renesas ForgeFPGA SLG47910 (Hot-Swapped over SPI)"]
        QIMG["sqc_quantum.bin (ID 0x51)\n20.00 MHz PLL · 2.5 MHz SPI\n1–9q In-BRAM Clifford+T Engine"]
        KIMG["sqc_mlkem.bin (ID 0x50)\n12.24 MHz PLL · 1.5 MHz SPI\n256-coeff NTT / INTT Engine"]
    end

    UI <-->|"HTTP JSON\n127.0.0.1:8765"| SRV
    UI <-->|"Hosted Studio via Web Serial"| PROTO
    SRV --- OPT
    SRV --- X255
    SRV <-->|"USB-UART 115200 baud\nCOBS + CRC-16"| PROTO
    PROTO --> QSW
    PROTO --> PQC
    PQC --> SHA
    FS -->|"Runtime Bitstream Load\n(~1 s hot-swap)"| QIMG
    FS -->|"Runtime Bitstream Load"| KIMG
    QSW <-->|"1-bit SPI (Mode A/B)"| QIMG
    PQC <-->|"1-bit SPI (NTT/INTT)"| KIMG
```

**Why one persistent serial session?**  
Opening a serial port can reset the ESP32-S3. Studio holds a persistent connection and serializes complete device requests so another tab cannot change the active FPGA image or overwrite a state between readback chunks.

---

## 2. Dual-Chip Memory Map & Why We Don't Fill 100% RAM

The Shrike-Fi has two separate chips with different memory pools. HELLO reports the currently free internal heap. The PlatformIO memory summary counts static allocations separately.

```mermaid
flowchart TB
    subgraph BOARD["Vicharak Shrike-Fi (Base Board)"]
        direction LR
        subgraph ESP["ESP32-S3FN8 (MCU)"]
            E_SRAM["Internal SRAM: 512 KiB total\n• Static DRAM pool: 320 KiB\n  (104,432 B used = 31.9%)\n• Free internal heap: ~264 KiB\n  (269,968 B observed)"]
            E_ALLOC["SQC-1 Firmware Slices:\n• g_sw_state[4096]: 16 KiB (12q)\n• ML-KEM + SLH-DSA workspaces\n• SPI / UART / rsp buffers\n• FreeRTOS & USB-CDC headroom"]
            E_FLASH["On-Package QSPI Flash: 8 MB\n• Firmware (~372 KB)\n• LittleFS: 2 x 46,408 B bitstreams"]
            E_PSRAM["External PSRAM: 0 MB\n(unpopulated on this board;\noptional up to 8 MB on variants)"]
        end

        subgraph SLG["Renesas SLG47910 (FPGA)"]
            F_BRAM["Block SRAM (8 x SLG_BRAM): 4 KiB (32 kb)\n• Quantum uses 4 slices = 2 KiB (512 amps = 9q)\n• 4 slices unused (mux cost blows LUT budget)\n• ML-KEM uses 2 slices = 1 KiB (512 x 12-bit)"]
            F_LUTRAM["Distributed LUTRAM (40 x RBB6M): 640 B (5 kb)\n• Quantum uses 16/40 sites (40%)\n• ML-KEM uses 0/40 sites (0%)"]
            F_LUT["Logic Fabric: 560 SLG_LUT (6-LUT)\n+ 560 SLG_LUTL (paired 5-LUT halves)\n= 1,120 half-LUTs · 1,120 DFFs · 0 DSPs"]
        end
    end
    E_SRAM --- E_ALLOC
```

### Why We Don't Fill All Available Memory
1. **Inside the `SLG47910` FPGA (`2 KiB` of `4 KiB` BRAM used):**
   - `sqc_quantum.bin` is already at **`478 / 560 SLG_LUT (85%)`** and closes worst-case timing at **`20.51 MHz`** for a **`20.00 MHz`** clock (only **`0.51 MHz` margin**).
   - We replaced the earlier dual-bank ping-pong BRAM layout with a single-bank in-place `1024 × 16` BRAM ([bram_pingpong.v](../fpga/rtl/quantum/bram_pingpong.v)) to remove mux logic so it actually fits and passes timing.
   - Using the South BRAM bank (`4` extra slices) adds address decoding and output muxing — risking placement/timing failure for **only +1 qubit (`9 → 10`)**.
2. **Inside the `ESP32-S3FN8` MCU (16 KiB static state buffer in the standard build)**
   - Quantum memory doubles with every qubit (`4 B` per complex `Q2.14` amplitude: `int16_t re` + `int16_t im`).
   - On GHZ-10, the median SPI time dropped from 399.462 ms to 41.639 ms. FPGA compute stayed at 3.328 ms. Reading all 1,024 amplitudes over UART now dominates the elapsed time. See the [measurements](TECHNICAL_REPORT.md).

---

## 3. Qubit Scaling Graph & Table

Every added qubit **doubles** the state vector size (`2^n × 4 bytes`):

```mermaid
xychart-beta
    title "Q2.14 Quantum State Vector Size by Qubit Count (4 Bytes / Amplitude)"
    x-axis ["9q (FPGA)", "10q (Max BRAM)", "11q", "12q (Live Cap)", "13q", "14q", "15q", "16q (unsupported)"]
    y-axis "Memory (KiB)" 0 --> 280
    bar [2, 4, 8, 16, 32, 64, 128, 256]
    line [2, 4, 8, 16, 32, 64, 128, 256]
```

| Qubits | Amplitudes ($2^n$) | `Q2.14` Size | Where It Lives | Status / Bottleneck |
| :---: | :---: | :---: | :--- | :--- |
| **9 q** | `512` | **`2 KiB`** | Single FPGA state bank (4/8 slices) | Live. Each native gate uses a command and telemetry poll. The state stays in BRAM. |
| **10 q** | `1,024` | **`4 KiB`** | MCU SRAM with FPGA tiles | Live. GHZ-10 median 45.34 ms on the board, 440.09 ms including serial readback. |
| **12 q** | `4,096` | **`16 KiB`** | Tiled in MCU SRAM (`g_sw_state`) | **Built & live** — current firmware cap (`n_qubits <= 12`) |
| **14 q** | `16,384` | **`64 KiB`** | MCU SRAM | Available in the experimental large build. Compile-tested only. |
| **15 q** | `32,768` | **`128 KiB`** | MCU SRAM | Experimental build uses 219,120 B static RAM. No live measurement. |
| **16 q** | `65,536` | **`256 KiB`** | Would need a different memory layout and protocol | Unsupported |
| *(20 q)* | *`1,048,576`* | *`4 MiB`* | *Only on an `8 MB` PSRAM Shrike-Fi variant* | *PSRAM unpopulated on this base board* |

---

## 4. FPGA Personalities & Utilization Graphs

Rather than cramming quantum gates and lattice math into `560 SLG_LUT` at once, SQC-1 hot-swaps two compact bitstreams from LittleFS:

```mermaid
xychart-beta
    title "SLG47910 Resource Utilization (%) — Quantum vs ML-KEM"
    x-axis ["SLG_LUT (of 560)", "SLG_LUTL (of 560)", "SLG_RAM (of 40)", "SLG_BRAM (of 8)"]
    y-axis "Used (%)" 0 --> 100
    bar [85, 18, 40, 50]
    bar [79, 17, 0, 25]
```
*(Series 1 = `sqc_quantum.bin` · Series 2 = `sqc_mlkem.bin`)*

### Block Diagrams of Both Bitstreams

```mermaid
flowchart LR
    subgraph QTOP["sqc_quantum.bin (ID 0x51 · 20.00 MHz PLL · Fmax 20.51 MHz)"]
        QSPI["spi_slave_if.v\n(2.5 MHz SPI)"] --> QFSM["Micro-Op Sequencer\n+ 24-bit cyc_cnt"]
        QFSM --> QALU["clifford_alu.v\n+ 14-cycle CSD 1/sqrt(2)"]
        QALU <--> QBRAM["bram_pingpong.v\nSingle-Bank 1024 x 16\n(4 SLG_BRAM = 2 KiB)"]
        QFSM --> QLED["Busy LED Pulse"]
    end

    subgraph KTOP["sqc_mlkem.bin (ID 0x50 · 12.24 MHz PLL · Fmax 13.22 MHz)"]
        KSPI["spi_slave_if.v\n(1.5 MHz SPI)"] --> KFSM["NTT / INTT Controller\n(LOAD_TWIDDLES/POLY,\nRUN_NTT/INTT, READ_POLY)"]
        KFSM --> KALU["modmul_3329.v\nUnified mod_alu_3329"]
        KALU <--> KBRAM["512 x 12-bit BRAM\n(2 SLG_BRAM)\n256 coeffs + twiddles"]
    end
```

- **Why `sqc_mlkem.bin` doesn't include `BASEMUL_ACC`:** Combining polynomial pointwise multiply-accumulate with NTT/INTT hit **`646 / 560 SLG_LUT`** and failed placement. Scoping the FPGA strictly to `NTT/INTT` keeps it at **`443 / 560 SLG_LUT (79%)`** with clean timing closure.
- **Why `20.00 MHz` / `12.24 MHz` instead of `50 MHz`:** `SLG_BRAM` reads cap at `22.6 ns` (`45 MHz`), and routing/LUT depth sets worst-case corner `Fmax` at `20.51 MHz` (Quantum) and `13.22 MHz` (ML-KEM). SPI clock stays at `2.5 MHz` / `1.5 MHz` (`>= 8×` oversampling).

---

## 5. Execution Flow — Resident (1–9q) vs Tiled (10–12q)

```mermaid
sequenceDiagram
    autonumber
    participant UI as SQC-1 Studio
    participant MCU as ESP32-S3FN8
    participant FPGA as SLG47910 (0x51)

    rect rgb(225, 245, 232)
        Note over UI,FPGA: Mode A — FPGA_RESIDENT (1–9 qubits)
        UI->>MCU: Upload circuit micro-ops (COBS + CRC-16)
        MCU->>FPGA: Configure width and initialize the state
        loop Each native gate
            MCU->>FPGA: Four-byte SPI command
            FPGA->>FPGA: Read/ALU/Write 1024x16 BRAM @ 20 MHz
            FPGA-->>MCU: Return telemetry and cycle count
        end
        FPGA-->>MCU: Read back final state once
        MCU-->>UI: Q2.14 state and timing metrics
    end

    rect rgb(252, 236, 224)
        Note over UI,FPGA: Mode B — FPGA_TILED (10–12 qubits, GHZ-10 median 3.328 ms FPGA, 41.639 ms SPI)
        UI->>MCU: Upload 10q circuit
        loop Local gate groups and cross-tile pairs (3 tile operations for GHZ-10)
            MCU->>FPGA: SPI write 512-amp tile (2 KiB)
            FPGA->>FPGA: Apply all eligible gates in order
            FPGA-->>MCU: SPI read updated 512-amp tile (2 KiB)
        end
        MCU-->>UI: Final 10q state + spi_us vs fpga_us split
    end
```

---

## 6. Did We Reach the "Final Force" of the Board?

- **FPGA logic (`SLG47910`): Yes, practically.** `85% SLG_LUT` on Quantum (`0.51 MHz` worst-case Fmax margin) and `79% SLG_LUT` on ML-KEM (`0.98 MHz` margin).
- **Board width.** The standard build supports 12 qubits. The optional 15-qubit build compiles. A 128 KiB state alone needs at least 11.38 seconds to read at 115200 baud.

> **How many qubits did we fit?**
> The FPGA simulates nine qubits in its 2 KiB state bank. With the ESP32-S3 holding the full vector and the FPGA processing tiles, we verified up to 12 qubits on the board. Browser and Python simulation support 15.

---

## 7. Real Silicon vs Host Simulation Matrix

Studio unlocks after the USB and FPGA checks. This table shows which operations run on the board and which calculations the browser or local server performs during a connected session.

| Studio Mode / Feature | Where It Runs | Real Chip Used |
| :--- | :--- | :--- |
| **Quantum Computer (1–9q, `SLG47910 FPGA`)** | **Real FPGA** (`FPGA_RESIDENT`) | `SLG47910` (`sqc_quantum.bin`) + `ESP32-S3` |
| **Quantum Computer (10–12q, `FPGA Tiled`)** | **Real FPGA + MCU** (`FPGA_TILED`) | `SLG47910` tiles + `ESP32-S3` SRAM |
| **Quantum Computer (`ESP32-S3 CPU`)** | **Real MCU** (`ESP32_SW`) | `ESP32-S3FN8` (`Q2.14` reference) |
| **Reference calculations** | Python or JavaScript compares the received state to a floating-point reference | Available with a board session |
| **Pulse Board LED** | **Real FPGA** | `SLG47910` 9q burst + `cyc_cnt` |
| **Verify FPGA vs ESP32** | **Real FPGA vs Real MCU** | Side-by-side bit-exact check |
| **Optical Bench (all 6 experiments)** | Host UI / Python simulation | None (educational physics sandbox) |
| **PQC — Threat & Standards / Mosca Calc** | Host UI interactive model | None (reference & risk calculator) |
| **PQC — Hybrid `X25519 + ML-KEM`** | **Hybrid** (Browser or Python `X25519` + **Real Board `ML-KEM`**) | `SLG47910` (`0x50`) + `ESP32-S3` |
| **PQC — `ML-KEM-{512,768,1024}` & NTT** | **Real FPGA vs Real MCU** | `SLG47910` (`0x50`) + `ESP32-S3` |
| **PQC — `SLH-DSA-SHA2-128f`** | **Real MCU HW Crypto** | `ESP32-S3` SHA-256 DMA (`esp_sha`) |

---

## 8. Quantum Computer Lab (All Presets & Tools)

The interactive composer lets you place **`H, X, Y, Z, S, S†, T, T†, CNOT, CZ, SWAP, • Ctrl, Erase`** gates on wires, step column-by-column (`Step ▶`), inspect any qubit on a **draggable 3D Bloch sphere**, view **Raw BRAM `Q2.14` hex** (e.g. `0x2D41 = +11585 / 16384 = 0.70709`), measure shots (`256 / 1024 / 4096`), and read plain-English result analysis.
### Editing and comparing circuits

- Drag gates from the palette or move an existing gate with its controls. Use Undo and Redo for circuit edits. Save stores named circuits in this browser. Export JSON to move a run between browsers or keep a copy.
- Import a single-register, unitary subset of OpenQASM 2 or 3. Supported gates include X, Y, Z, H, S, S†, T, T†, SWAP and controls. Export produces OpenQASM 3. Measurements, classical conditions, custom gate definitions and parameterized rotations are outside this subset.
- **Verify FPGA vs ESP32** compares every Q2.14 amplitude. **Check with Qiskit** compares the independent Python f64 model against Qiskit Statevector. A successful Qiskit check alone says nothing about board execution.
- Entropy bars report each qubit’s reduced-state entropy in bits before measurement. For a pure circuit state, one bit means that qubit is maximally entangled with the remaining wires. Click a bar to inspect the Bloch vector.
- Readout noise independently flips each measured bit with the chosen probability. The ideal state and entropy are unchanged. Reuse a seed on the same backend to repeat the shot histogram. One-shot measurement draws a fresh sample from the complete distribution.
- Pin runs of the same width to see the total variation distance from the first pinned distribution. **Profile ×5** collects five wall times and timing receipts. The p95 is the slowest of these five runs. The [board benchmark](TESTING.md) uses a separate serial harness.

| Preset | Qubits | What It Demonstrates |
| :--- | :---: | :--- |
| **Bell Pair `\|Φ+⟩`** | 2 | Superposition + entanglement (`50% \|00⟩`, `50% \|11⟩`, zero `\|01⟩/\|10⟩`). |
| **GHZ State** | 3 | 3-qubit multipartite entanglement (`\|000⟩ + \|111⟩`). |
| **Interference `H·Z·H`** | 1 | Phase flip turned into a bit flip (`\|0⟩ → \|1⟩`) via constructive/destructive interference. |
| **Phase Rotation `H·T⁴·H`** | 1 | Four `π/4` phase gates (`T⁴ = Z`) prove coherent phase accumulation (`\|0⟩ → \|1⟩`). |
| **Deutsch–Jozsa** | 4 | Decides balanced vs constant oracle in a single query. |
| **Bernstein–Vazirani `s=101`** | 4 | Recovers hidden 3-bit string `101` in one oracle call. |
| **Grover Search `\|1011⟩`** | 4 | Amplitude amplification boosts marked item `\|1011⟩` to **`P = 0.90775`** on real FPGA. |
| **3-Qubit QFT** | 3 | Quantum Fourier Transform turning computational state into phase frequencies. |
| **5-Qubit Bit-Flip QEC** | 5 | Encodes 1 logical qubit, injects a bit flip on `q1`, extracts syndrome `11`, recovers **`P = 0.99996`**. |
| **10-Qubit Tiled GHZ** | 10 | Demonstrates Mode B `FPGA_TILED` streaming across `ESP32-S3` SRAM ↔ `SLG47910` BRAM. |

---

## 9. Optical Bench Lab (Interactive Physics Simulations)

All six experiments run locally in the browser / Python backend to build intuition behind quantum hardware and quantum communication:

| Experiment | Physics Model / Controls | What You See |
| :--- | :--- | :--- |
| **Mach–Zehnder Interferometer (MZI)** | Slider for phase shift `φ` (`0°–360°`); `P(D0) = cos²(φ/2)`, `P(D1) = sin²(φ/2)` | Wave interference redirecting 1,000 simulated single photons between detectors `D0` and `D1`. |
| **Malus's Law Polarization** | Input state (`\|H⟩, \|V⟩, \|D⟩, \|A⟩, \|R⟩/\|L⟩`) + analyzer angle `θ` (`0°–180°`) | Transmitted `cos²(Δθ)` vs absorbed fraction; circular polarization stays 50/50. |
| **Double-Slit Photon Dots** | Slit separation `d` (`2–10`) + accumulated photons (`50–2000`) | Individual dot arrivals gradually forming an interference fringe pattern. |
| **Quantum Teleportation** | Input state (`T\|+⟩, \|+⟩, \|−⟩, \|+i⟩, \|1⟩`) | Bell measurement + 2 classical correction bits recreating the unknown state on Bob's qubit without cloning. |
| **BB84 Quantum Key Distribution** | Eve intercept rate (`0%–100%`), `256` photons | Sifted key bits + **QBER** rising toward `~25%` when Eve eavesdrops, exposing interception. |
| **CHSH Bell Test** | `512 / 2048 / 8192` shots per setting | Quantum correlation **`S > 2`** (approaching Tsirelson's `2√2 ≈ 2.828`), violating classical Bell bound `S ≤ 2`. |

---

## 10. Post-Quantum Cryptography (PQC) Lab & Benchmarks

> For the full visual PQC deep dive (Mosca's Theorem flowchart, key/signature size graphs, `ML-KEM` FO sequence diagram, 7-stage NTT pipeline, LWE noise margin chart, and `SLH-DSA` Merkle/WOTS+/FORS hypertree), see **[PQC_GUIDE.md](PQC_GUIDE.md)**.

### 10.1 Modules Inside the PQC Lab
1. **Threat & Standards:**
   - Interactive **"Harvest Now, Decrypt Later" calculator (Mosca's Theorem):** warns whenever `X + Y > Z` (*shelf life* + *migration time* > *years until a cryptographically relevant quantum computer*).
   - **Shor vs Grover impact table** (RSA/ECC broken exponentially by Shor; AES-256/SHA-256 only halved in security margin by Grover).
   - **NIST 2024–2026 standards overview:** `ML-KEM` (FIPS 203), `ML-DSA` (FIPS 204), `SLH-DSA` (FIPS 205), `HQC`, and `FN-DSA`.
2. **Hybrid key exchange demo (`X25519 + ML-KEM-768`)**
   - The host runs X25519 and the board runs ML-KEM. For ML-KEM-768, client key material occupies 1,216 bytes. The [PQC guide](PQC_GUIDE.md) explains what those bytes include.
   - Both toggles set hypothetical assumptions for the display. The demo establishes no TLS connection.
3. **`ML-KEM` (FIPS 203) & 7-Stage NTT:**
   - Compare ML-KEM-512, 768 or 1024 key generation, encapsulation and decapsulation using the same 96 input bytes on the FPGA-assisted and ESP32 software paths.
   - The tamper check compares the result with the unmodified shared secret. The normal ML-KEM path uses implicit rejection.
   - **LWE noise margin readout:** measured margins `624 / 639 / 688` vs decode threshold `q/4 = 832`.
   - The host models the seven NTT layers. The board supplies the forward and inverse transform endpoints for comparison.
4. **`SLH-DSA-SHA2-128f` (FIPS 205):**
   - Stateless hash-based signatures (`pk = 32 B`, `sk = 64 B`, `sig = 17,088 B`) accelerated by the **ESP32-S3's hardware SHA-256 DMA (`esp_sha`)**, verifying both valid and tampered messages live.

### 10.2 Live hybrid agreement and FPGA image selection

```mermaid
sequenceDiagram
    autonumber
    participant UI as SQC-1 Studio
    participant SRV as studio_server.py (X25519)
    participant MCU as ESP32-S3FN8 (PQC + HW SHA)
    participant FPGA as SLG47910

    UI->>SRV: Start X25519 + ML-KEM-768 demo
    SRV->>SRV: Compute RFC 7748 X25519 agreement
    SRV->>MCU: HOST_PQC_MLKEM_KEM (parameter 1, flags 0)
    MCU->>FPGA: Use ML-KEM image 0x50, loading it from LittleFS if needed
    MCU->>FPGA: Offload 256-coeff NTT / INTT over 1.5 MHz SPI
    FPGA-->>MCU: Transformed polynomials (0 mismatches)
    MCU->>MCU: Complete ML-KEM on the MCU
    MCU-->>SRV: Return demo material and timing
    SRV->>SRV: Compute SHA3-256(ssX || ssK || AlicePub || BobPub) for each side
    SRV-->>UI: Report equality and show hypothetical scenario separately
```

### 10.3 Earlier ML-KEM latency measurements, before the SPI update

```mermaid
xychart-beta
    title "End-to-End ML-KEM Time on Shrike-Fi (ms, Lower Is Faster)"
    x-axis ["ML-KEM-512 (k=2)", "ML-KEM-768 (k=3)", "ML-KEM-1024 (k=4)"]
    y-axis "Total Time (ms)" 0 --> 620
    bar [290.1, 422.6, 573.0]
    bar [77.4, 125.5, 190.9]
```
*(Series 1 = FPGA NTT offload over `1.5 MHz` 1-bit SPI · Series 2 = `240 MHz` ESP32-S3 software)*

**Why is the CPU faster end-to-end here?**  
Transferring `256`-coefficient polynomials over `1.5 MHz` 1-bit SPI costs far more time than executing the butterflies natively on the `240 MHz` dual-core `ESP32-S3`. Keeping both numbers side-by-side demonstrates a real hardware-engineering lesson: **an accelerator only wins when interconnect bandwidth matches compute speed.**

### 10.4 Board measurements

The GHZ-10 row reports medians from the updated firmware. Other timings are earlier observations retained for context. The [live checks](TESTING.md) exercise correctness separately. The [report](TECHNICAL_REPORT.md) gives both sets of quantum measurements.

| Workload | Backend | Verified Result | Measured Timing |
| :--- | :--- | :--- | :--- |
| **Bell Pair Verify** | `FPGA_RESIDENT` vs `ESP32_SW` | Bit-exact match, max err `1.4e-5` | `158` FPGA cycles |
| **`GROVER-4` (`\|1011⟩`)** | `FPGA_RESIDENT` (4q) | `P = 0.90775`, max err `0.000366` | `12,936` cyc (`646 µs` FPGA, `3,836 µs` SPI, `4,575 µs` total) |
| **`GHZ-10`** | `FPGA_TILED` (10q) | All 1,024 amplitudes matched the ESP32 reference in each of 10 runs | 66,560 cycles, 3.328 ms FPGA, 41.639 ms SPI, 3 tile operations |
| **5q Bit-Flip QEC** | `FPGA_RESIDENT` (5q) | Syndrome `11 (flip q1)`, recovered `P = 0.99996` | Max err `1.4e-5` |
| **ML-KEM NTT/INTT** | FPGA `0x50` hot-swap | Input plus 7 stages, 0 forward or roundtrip mismatches | 1,191.18 ms including image load |
| **ML-KEM-512 / 768 / 1024** | FPGA vs ESP32 SW | All `ss_match=True`, FO reject `True` (`624/639/688` vs `832`) | HW `290.1 / 422.6 / 573.0 ms` · SW `77.4 / 125.5 / 190.9 ms` |
| **SLH-DSA-SHA2-128f** | ESP32-S3 HW SHA-256 DMA | Valid `True`, tamper rejected `True` (`sig=17,088 B`) | KeyGen `146 ms`, Sign `3,422 ms` (`105,199` hashes), Verify `199 ms` (`6,113` hashes) |
| **Hybrid `X25519 + ML-KEM-768`** | Host RFC 7748 + Shrike-Fi | 1,216 B client key material, combined values matched | `mlkem = 294.6 ms`, `x25519 = 8.8 ms` |

---

## 11. Honesty Guarantee — Wire Trace, Verify & Guide Mode

- **Hardware errors.** Studio reports connection or firmware errors if a board request fails. Check for the UART label on the back, close other serial clients and reconnect the board.
- **Wire trace.** View up to 20 decoded bytes per direction, frame lengths, CRC bytes, sequence numbers and round-trip timing. The preview omits COBS encoding.
- **`Pulse Board LED`:** Sends a burst of 9-qubit gates (`2,510,848` FPGA cycles, `992.17 ms` measured) so you can physically watch the FPGA busy LED blink.
- **Verify FPGA vs ESP32.** The comparison checks all `2^n` raw pairs by index. The display limit of 64 states only affects the result table. Extra outcomes contribute to the Other count and probability.

### Using Guide mode

Open the [board explorer](https://quantum-shrike.vercel.app/#explorer) and point the antenna to the right. Check **Front** and **Back** to find the USB-C socket marked UART. **Logical view** traces what happens between pressing Run and seeing results. Open the [full diagram](../site/architecture.png) or its [editable Excalidraw source](../site/shrike.excalidraw).

After Studio confirms the board, **Guide mode** starts with the current experiment. **All 21 experiments** lets you jump to any of the following groups. Each lesson highlights a control, walks through a run and explains what to look for. Open the question below the instructions for an extra explanation, such as why the Bell circuit only shows 00 and 11.

| Lab | Experiments | A good first comparison |
|---|---|---|
| Circuit lab (10) | Bell pair, three-wire GHZ, interference, phase rotation, Deutsch–Jozsa, Bernstein–Vazirani, Grover search, Fourier transform, error correction and ten-wire GHZ | Try Bell and then three-wire GHZ. Look for two matching bits and then three. Compare the chips to check every stored number. |
| Optical bench (6) | Two light paths, polarisation, double slit, teleportation, BB84 and CHSH | Collect 50 simulated dots in the double slit model, then 2,000. Look for the gaps between bright bands. |
| PQC lab (5) | Migration timeline, ML-KEM, seven-stage NTT, hybrid exchange and SLH-DSA | In the signature lesson, the first check accepts the original signature. The second passes when a one-bit change to the signature is rejected. |

The optical bench and timeline are software models. Circuit lessons use the board, and the guide points out where your computer helps with the cryptography demos. Use only disposable test data. Choose **Continue** for the next lesson or **Finish** to explore the controls yourself. **Exit** or Escape closes the guide.
