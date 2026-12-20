"""Regenerate the research note from paired, raw Shrike-Fi timings."""
import json
import math
import statistics
from pathlib import Path

root = Path(__file__).resolve().parents[1]
docs = root / "docs"
metrics = []
for version in ("v1", "v2"):
    path = docs / "data" / f"board-{version}.json"
    data = json.loads(path.read_text())
    for name, study in data["workloads"].items():
        rows = study["samples"]
        def stat(key, p95=False):
            values = sorted(r[key] for r in rows)
            return values[math.ceil(0.95*len(values))-1] if p95 else statistics.median(values)

        if study["amplitudes_checked_per_run"] != 1024 or len(rows) < 2:
            raise ValueError(f"Incomplete series {name}")
        metrics.append(dict(workload=name, version=version, runs=len(rows),
                            board=stat("board_us")/1000, board95=stat("board_us", True)/1000,
                            wall=stat("wall_ms"), wall95=stat("wall_ms", True),
                            spi=stat("spi_us")/1000, cycles=stat("cycles"), tiles=stat("tiles")))

def pair(name):
    old, new = [m for m in metrics if m["workload"] == name]
    if old["cycles"] != new["cycles"]:
        raise ValueError("FPGA cycle counts changed")
    return old, new

a, b = pair("ghz10")
c, d = pair("cross10")
table = "\n".join(
    f"| {m['workload']} | {m['version']} | {m['runs']} | {m['tiles']:.0f} | {m['cycles']:,.0f} | "
    f"{m['spi']:.3f} | {m['board']:.3f} | {m['board95']:.3f} | {m['wall']:.3f} | {m['wall95']:.3f} |"
    for m in metrics)
report = f"""# Scheduling quantum gates on a 2 KiB FPGA state buffer

**SQC-1 technical report** · Vicharak Shrike-Fi · ESP32-S3FN8 and SLG47910

## Abstract

Grouping consecutive gates within a tile and transferring aligned SPI buffers reduced
median GHZ-10 board latency from {a['board']:.2f} ms to {b['board']:.2f} ms
({a['board']/b['board']:.2f}×). Including serial state readback, the ratio was
{a['wall']/b['wall']:.2f}×. The FPGA performed the same {b['cycles']:,.0f} compute cycles.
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
{table}

## Interpretation

GHZ-10 needs two local tiles and one cross-tile operation. Reusing each local tile
reduces its total state payload from {a['tiles']*4:.0f} to {b['tiles']*4:.0f} KiB.
The second circuit retains {d['tiles']:.0f} transfers and still improves by
{c['board']/d['board']:.2f}× on the board. Its behavior is consistent with reduced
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
"""
(docs / "TECHNICAL_REPORT.md").write_text(report)
(docs / "data/summary.json").write_text(json.dumps(metrics, indent=2)+"\n")
print(f"GHZ-10 board {a['board']/b['board']:.2f}x, full readback {a['wall']/b['wall']:.2f}x")
