# Scheduling quantum gates on a 2 KiB FPGA state buffer

**SQC-1 technical report** · Vicharak Shrike-Fi · ESP32-S3FN8 and SLG47910

## Abstract

Grouping consecutive gates within a tile and transferring aligned SPI buffers reduced
median GHZ-10 board latency from 404.27 ms to 45.34 ms
(8.92×). Including serial state readback, the ratio was
1.81×. The FPGA performed the same 66,560 compute cycles.
All returned states matched the ESP32 Q2.14 reference byte for byte.

## Method

The state vector holds 1,024 complex amplitudes at four bytes each. The 20 MHz
quantum image processes 512 at once. An ESP32-S3 transfers state blocks at
2.5 MHz over SPI. The host uses a persistent 115200-baud serial session.

We measured the installed original application and then the updated standard build
on the same board without replacing the FPGA images. GHZ-10 applies H to q0
followed by nine X gates controlled by q0. The second circuit alternates local
and cross-tile operations including two SWAP gates. Exact sequences are in
[bench_board.py](../host/bench_board.py).

Before each series the ESP32 software backend computed a reference. Each trial
checked all 1,024 amplitudes. Wall time includes the run command, two 512-amplitude
readbacks and the metrics request. Board time comes from the firmware timer.
SPI includes link and polling overhead. Percentiles use nearest rank.

## Results

All time columns are in milliseconds. SPI is a median. A tile is one full write/read pair.

| Workload | Build | Runs | Tiles | Cycles | SPI | Board median | Board p95 | Wall median | Wall p95 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ghz10 | v1 | 10 | 19 | 66,560 | 399.462 | 404.269 | 404.334 | 797.633 | 800.543 |
| cross10 | v1 | 10 | 9 | 99,328 | 189.300 | 195.794 | 195.868 | 586.615 | 589.720 |
| ghz10 | v2 | 10 | 3 | 66,560 | 41.639 | 45.343 | 45.436 | 440.089 | 442.460 |
| cross10 | v2 | 10 | 9 | 99,328 | 121.228 | 127.740 | 127.784 | 521.199 | 523.187 |

## Interpretation

GHZ-10 needs two local tiles and one cross-tile operation. Reusing each local tile
reduces its total state payload from 76 to 12 KiB.
The second circuit retains 9 transfers and still improves by
1.53× on the board. Its behavior is consistent with reduced
per-byte driver overhead. The experiment changes both scheduling and transfer
implementation together, so it cannot isolate their individual effects.

## Limits and replication

These are short, sequential measurements on one device. They exclude initial FPGA
loading and browser rendering. Ten trials make p95 the largest observation.
Fixed-point agreement demonstrates reproducibility within this implementation.
No claim of quantum advantage follows from these timings.

The standard state buffer is 16 KiB for 12 wires. A compiled 15-wire configuration
uses 128 KiB for amplitudes and 219,120 bytes of total static RAM. A single dense
15-wire state readback alone takes at least 11.38 s at 115200 baud with 8N1.
That build remains experimental and has no board performance claim.

Run `make report` to recompute this note from [original](data/board-v1.json)
and [updated](data/board-v2.json) samples. See [testing](TESTING.md) for live replication.
