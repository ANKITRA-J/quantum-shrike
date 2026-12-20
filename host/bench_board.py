"""Measure complete state readbacks on a Shrike-Fi. Stop Studio before running."""
import argparse
import json
import math
import statistics
import struct
import time
from pathlib import Path

import sqc_proto as p
from studio_server import ShrikeSession


def workloads():
    yield "ghz10", 10, [(4, 0, 0, 0)] + [(1, q, 0, 1) for q in range(1, 10)]
    yield "cross10", 10, [(4, 9, 0, 0), (9, 9, 1, 0), (1, 9, 0, 2),
                           (4, 0, 0, 0), (9, 0, 9, 0), (7, 9, 0, 0)]


def run(session, backend, width, ops, legacy):
    enc = p.pack_uop24 if legacy else p.pack_uop32
    op = p.HostOpcode.Q_RUN_CIRCUIT if legacy else p.HostOpcode.Q_RUN_V2
    payload = bytes([backend, width, len(ops)]) + b''.join(enc(*g) for g in ops)
    start = time.perf_counter()

    def ask(cmd, data=b""):
        reply, body, _ = session.xfer(cmd, data)
        if reply != cmd or body[:2] != bytes([0, backend]):
            raise RuntimeError(f"Unexpected board response to {cmd.name}: {body[:2].hex()}")
        return body

    if len(ask(op, payload)) != 2:
        raise RuntimeError("Expected a chunked reply")
    state = bytearray()
    for offset in range(0, 1 << width, 512):
        chunk = struct.pack("<HH", offset, 512)
        body = ask(p.HostOpcode.Q_READ_RESULTS, chunk)
        if body[2:6] != chunk or len(body) != 2054:
            raise RuntimeError("State chunk mismatch")
        state.extend(body[6:])
    _, _, n, overflow, cycles, fpga, spi, total, tiles = struct.unpack(
        "<BBBBIIIII", ask(p.HostOpcode.Q_GET_METRICS))
    if n != width or overflow:
        raise RuntimeError("Bad metrics")
    return state, dict(wall_ms=round((time.perf_counter()-start)*1000, 3),
                       board_us=total, fpga_us=fpga, spi_us=spi, cycles=cycles, tiles=tiles)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--legacy", action="store_true", help="Measure the original v1 firmware")
    parser.add_argument("--repeats", type=int, default=10)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.repeats <= 100:
        parser.error("Use 1 to 100 repetitions")
    session = ShrikeSession(args.port)
    session.ensure_personality(p.FpgaPersonality.QUANTUM)
    results = {"command": "legacy" if args.legacy else "v2", "workloads": {}}
    for name, n, ops in workloads():
        rows = []
        expected, _ = run(session, p.QuantumBackend.ESP32_SW, n, ops, args.legacy)
        if not any(expected):
            raise RuntimeError("Empty CPU reference")
        for _ in range(args.repeats):
            actual, row = run(session, p.QuantumBackend.FPGA_TILED, n, ops, args.legacy)
            if actual != expected:
                raise RuntimeError(f"{name} did not match the ESP32 over all {1<<n} amplitudes")
            rows.append(row)
        summary = {}
        for key in ("wall_ms", "board_us", "spi_us", "tiles", "cycles"):
            samples = sorted(r[key] for r in rows)
            summary[key] = {"median": round(statistics.median(samples), 4),
                            "p95": samples[math.ceil(0.95*len(samples))-1]}
        results["workloads"][name] = dict(amplitudes_checked_per_run=1 << n, summary=summary, samples=rows)
        print(name, summary, flush=True)
    args.output.write_text(json.dumps(results, indent=2) + "\n")


if __name__ == "__main__":
    main()
