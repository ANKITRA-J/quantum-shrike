# SQC-1 implemented protocol

This describes the two images in [firmware/data/fpga](../firmware/data/fpga) and the standard [ESP32-S3 firmware](../firmware/src/main.cpp). The [original proposal](SQC-1_SPEC.md) preserves earlier targets. The [C++ constants](../common/sqc_protocol.h) and [Python codec](../host/sqc_proto.py) define the wire values.

## Serial transport

USB UART uses 115200 baud, 8N1. Encode each packet with COBS and append `00`. Ignore empty frames. All multibyte integers are little-endian. The decoded frame contains, in order,

| Field | Bytes | Value |
|---|---:|---|
| Magic | 2 | `51 53` |
| Protocol | 1 | `01`, including for `Q_RUN_V2` |
| Sequence, opcode | 1 each | Echoed on success |
| Payload length | 2 | 0–4096 |
| Payload | variable | See commands below |
| CRC | 2 | CRC-16/CCITT-FALSE over header and payload, polynomial `1021` hex, initial `FFFF` hex |

An error reply has opcode `FF` and a status byte. Check the sequence, opcode, exact lengths and CRC before using a response. Studio holds the device lock across a complete request including image selection, execution, readback and metrics. Keep only one client connected to the port.

## Quantum commands

| Opcode | Request | Successful response |
|---|---|---|
| `10` HELLO | Empty | Protocol, active image, status, free internal heap in bytes (u32) |
| `11` LOAD | Image ID, `51` quantum or `50` ML-KEM | Status, image ID, load time in ms (u32) |
| `20` RUN | Backend, width, gate count, 3 bytes per gate | Status, backend, inline state for widths up to 9 |
| `23` RUN V2 | Backend, width, gate count, 4 bytes per gate | Same as `20` |
| `21` READ RESULTS | Offset and count in amplitudes (two u16) | Status, backend, echoed offset and count, state slice |
| `22` GET METRICS | Empty | Status, backend, width, overflow field, then five u32 values for cycles, FPGA µs, SPI µs, board µs, tile operations |

Use backend 0 for FPGA resident (1–9), 1 for tiled (10–12) or 2 for ESP32 software (1–12). A run starts in the all-zero basis state and accepts up to 64 instructions. The optional `shrike_fi_large` build raises the upper limit to 15 and has only been compiled. Studio keeps the standard hardware limit at 12. HELLO identifies the framing version, so it cannot establish support for `23`. Upgrade the application if Studio reports an unsupported command.

### Instructions

| Bits | Meaning |
|---|---|
| 31–30 | Reserved, zero |
| 29–24 | Control mask for q14 down to q9, V2 only |
| 23–20 | 0 NOP, 1 X, 2 Y, 3 Z, 4 H, 5 S, 6 S†, 7 T, 8 T†, 9 SWAP, 10 INIT_ZERO |
| 19–16 | Target index |
| 15–12 | Second SWAP index, zero for other instructions |
| 11–3 | Control mask for q8 down to q0 |
| 2–0 | Reserved, zero |

q0 is the least significant bit of the state index. Controls must be set to one for the operation to apply. Controls and operands must be disjoint and in range. NOP and INIT_ZERO take no controls. The original format cannot encode controls above q8. Studio uses V2 and reports errors if the firmware rejects it.

### State and timing

Each amplitude on the host link is two signed 16-bit values in **imaginary, real** order, scaled by 16384. The internal FPGA tile transfer uses **real, imaginary** order. The Q2.14 approximation to 1/√2 is 11585. For widths above nine, read the result before the next run. Studio requests 512 amplitudes per chunk, checks each header and compares all `2^n` raw pairs by index. The histogram only presents up to 64 rows and aggregates the rest.

The 20 MHz quantum engine uses one 1024 × 16-bit state bank and a 2.5 MHz SPI link. Firmware expands composite gates, sends individual native gate commands and reads telemetry. For tiled runs it groups consecutive local gates, filters high controls by tile and pairs amplitudes across tiles when a high target is needed. Each tile operation counts one 2 KiB write and one 2 KiB read. The reported overflow byte is reserved in this build and stays zero. Use the independent floating-point error and norm checks to assess accuracy.

## PQC demonstrations

The 12.24 MHz ML-KEM image uses 1.5 MHz SPI for forward and inverse transforms. The remaining KEM work runs on the ESP32. Opcodes `30` and `31` take 256 little-endian 16-bit coefficients. `32` runs a transform demo, `33` runs the KEM demo, and `34` runs SLH-DSA-SHA2-128f on the MCU. Studio limits signature messages to 200 UTF-8 bytes. See [PQC guide](PQC_GUIDE.md) for the lab scope and [tests](TESTING.md) for reference cases. Treat all keys and traces as demonstration data.
