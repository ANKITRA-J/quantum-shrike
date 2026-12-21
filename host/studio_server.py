#!/usr/bin/env python3
"""SQC-1 Studio v2 local server: persistent Shrike-Fi USB-UART bridge with full wire tracing.

Design invariant:
  NEVER silently fall back to host simulation when a hardware backend is requested.
"""
from __future__ import annotations

import argparse
import bisect
import cmath
import hashlib
import json
import math
import os
import random
import struct
import threading
import time
from collections import deque
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from shrike_port import choose_port
import sqc_cli as cli
import sqc_proto as p

ROOT = Path(__file__).resolve().parent
HTML_PATH = ROOT / "studio" / "index.html"
MOD_Q = 3329

OP_NAMES = {
    int(p.HostOpcode.DEV_HELLO): "DEV_HELLO",
    int(p.HostOpcode.DEV_LOAD_FPGA): "DEV_LOAD_FPGA",
    int(p.HostOpcode.Q_RUN_CIRCUIT): "Q_RUN_CIRCUIT",
    int(p.HostOpcode.Q_RUN_V2): "Q_RUN_V2",
    int(p.HostOpcode.Q_READ_RESULTS): "Q_READ_RESULTS",
    int(p.HostOpcode.Q_GET_METRICS): "Q_GET_METRICS",
    int(p.HostOpcode.PQC_MLKEM_NTT): "PQC_MLKEM_NTT",
    int(p.HostOpcode.PQC_MLKEM_INTT): "PQC_MLKEM_INTT",
    int(p.HostOpcode.PQC_MLKEM_DEMO): "PQC_MLKEM_DEMO",
    int(p.HostOpcode.PQC_MLKEM_KEM): "PQC_MLKEM_KEM",
    int(p.HostOpcode.PQC_SLHDSA_DEMO): "PQC_SLHDSA_DEMO",
    int(p.HostOpcode.ERR_RSP): "ERR_RSP",
}

PERS_NAMES = {
    0x00: "NONE",
    0x51: "QUANTUM (SLG47910)",
    0x50: "ML-KEM (SLG47910)",
    0x44: "ML-DSA (SLG47910)",
}


def _bitrev7(x: int) -> int:
    r = 0
    for b in range(7):
        if x & (1 << b):
            r |= 1 << (6 - b)
    return r


# ---- Pure-Python RFC 7748 X25519 (Curve25519 Montgomery ladder, zero external deps) ----
_X25519_P = (1 << 255) - 19
_X25519_A24 = 121665


def _x25519_clamp(k: bytes) -> int:
    b = bytearray(k)
    b[0] &= 248
    b[31] &= 127
    b[31] |= 64
    return int.from_bytes(b, "little")


def x25519_scalarmult(scalar_bytes: bytes, u_bytes: bytes) -> bytes:
    k = _x25519_clamp(scalar_bytes)
    u = int.from_bytes(u_bytes, "little") & ((1 << 255) - 1)
    x_1 = u
    x_2, z_2 = 1, 0
    x_3, z_3 = u, 1
    swap = 0
    p_mod = _X25519_P
    for t in range(254, -1, -1):
        k_t = (k >> t) & 1
        swap ^= k_t
        if swap:
            x_2, x_3 = x_3, x_2
            z_2, z_3 = z_3, z_2
        swap = k_t
        A = (x_2 + z_2) % p_mod
        AA = (A * A) % p_mod
        B = (x_2 - z_2) % p_mod
        BB = (B * B) % p_mod
        E = (AA - BB) % p_mod
        C = (x_3 + z_3) % p_mod
        D = (x_3 - z_3) % p_mod
        DA = (D * A) % p_mod
        CB = (C * B) % p_mod
        x_3 = pow(DA + CB, 2, p_mod)
        z_3 = (x_1 * pow(DA - CB, 2, p_mod)) % p_mod
        x_2 = (AA * BB) % p_mod
        z_2 = (E * (AA + _X25519_A24 * E)) % p_mod
    if swap:
        x_2, x_3 = x_3, x_2
        z_2, z_3 = z_3, z_2
    res = (x_2 * pow(z_2, p_mod - 2, p_mod)) % p_mod
    return res.to_bytes(32, "little")


def x25519_public(priv: bytes) -> bytes:
    return x25519_scalarmult(priv, (9).to_bytes(32, "little"))


def explain_quantum_result(n_qubits: int, uops: list[dict], probs: list[float], bloch_all: list[dict], max_err: float, origin: str) -> str:
    nz = [(i, pr) for i, pr in enumerate(probs) if pr > 1e-15]
    ent = [b["qubit"] for b in bloch_all if b["entangled"]]
    top_i, top_p = max(enumerate(probs), key=lambda x: x[1])
    top_lbl = f"|{top_i:0{n_qubits}b}⟩"
    src = {
        "SLG47910_FPGA": "real SLG47910 FPGA fabric",
        "ESP32_CPU": "ESP32-S3 CPU (Q2.14 software)",
        "HOST_SIM": "host floating-point simulator",
    }.get(origin, origin)

    if len(uops) == 0:
        return f"Initial ground state |{'0'*n_qubits}⟩ (100% probability). Place an H gate on q0 and click Run to create superposition."
    if len(nz) == 2 and abs(nz[0][1] - 0.5) < 0.03 and abs(nz[1][1] - 0.5) < 0.03:
        if nz[0][0] == 0 and nz[1][0] == (1 << n_qubits) - 1 and n_qubits >= 2:
            kind = "Bell pair" if n_qubits == 2 else f"{n_qubits}-qubit GHZ state"
            return (f"You created an entangled {kind} on {src}: only |{'0'*n_qubits}⟩ and |{'1'*n_qubits}⟩ appear (50%/50%). "
                    f"Every qubit shows ◆ (purity < 1) because measuring just one qubit collapses all others together. "
                    f"Max Q2.14 rounding error vs exact f64: {max_err:.6f}.")
    if 0.85 < top_p < 0.98 and len(nz) >= 2:
        return (f"Dominant outcome on {src} — {top_lbl} has {(top_p*100):.1f}% probability "
                f"in this state. "
                f"Max error vs f64: {max_err:.6f}.")
    if top_p > 0.98 and not ent:
        return (f"Deterministic outcome {top_lbl} ({(top_p*100):.2f}%) on {src}. "
                f"If you applied two H gates or H·Z·H / H·T⁴·H, waves recombined purely through interference to give one certain bitstring. "
                f"Max error vs f64: {max_err:.6f}.")
    if ent:
        return (f"Entangled multi-qubit state on {src}: qubits {', '.join(f'q{q}' for q in ent)} are correlated (purity < 1). "
                f"Most likely outcome: {top_lbl} ({(top_p*100):.1f}%). Try 'Measure 1 Shot' or inspect 'Raw BRAM Q2.14 Hex'.")
    return (f"Separable superposition on {src}: {len(nz)} active basis states, highest is {top_lbl} ({(top_p*100):.1f}%). "
            f"All qubits sit cleanly on the Bloch sphere surface (purity = 1). Max error vs f64: {max_err:.6f}.")


ZETAS = [pow(17, _bitrev7(k), MOD_Q) for k in range(128)]


def ref_ntt_stages(coeffs: list[int]) -> list[list[int]]:
    a = [c % MOD_Q for c in coeffs]
    stages = [a[:]]
    k = 1
    length = 128
    while length >= 2:
        for start in range(0, 256, 2 * length):
            z = ZETAS[k]
            k += 1
            for j in range(start, start + length):
                t = (z * a[j + length]) % MOD_Q
                u = a[j]
                a[j] = (u + t) % MOD_Q
                a[j + length] = (u - t) % MOD_Q
        stages.append(a[:])
        length //= 2
    return stages


def sim_f64_state(n_qubits: int, uops: list[dict]) -> list[complex]:
    n = 1 << n_qubits
    st = [0j] * n
    st[0] = 1.0 + 0j
    inv_sqrt2 = 1.0 / math.sqrt(2.0)

    for g in uops:
        op = int(g["op"])
        tgt = int(g.get("target", 0))
        swp = int(g.get("swap", 0))
        ctrl = int(g.get("ctrl", 0))
        if op == p.QMicroOp.INIT_ZERO:
            st = [0j] * n
            st[0] = 1.0 + 0j
            continue
        if op == p.QMicroOp.NOP or tgt >= n_qubits:
            continue
        if op == p.QMicroOp.SWAP:
            if swp >= n_qubits or swp == tgt:
                continue
            ba, bb = 1 << tgt, 1 << swp
            for i in range(n):
                if (i & ctrl) == ctrl and not (i & ba) and (i & bb):
                    j = (i | ba) & ~bb
                    st[i], st[j] = st[j], st[i]
            continue
        tmask = 1 << tgt
        for i0 in range(n):
            if (i0 & tmask) or (i0 & ctrl) != ctrl:
                continue
            i1 = i0 | tmask
            a0, a1 = st[i0], st[i1]
            if op == p.QMicroOp.X:
                st[i0], st[i1] = a1, a0
            elif op == p.QMicroOp.Y:
                st[i0], st[i1] = complex(a1.imag, -a1.real), complex(-a0.imag, a0.real)
            elif op == p.QMicroOp.Z:
                st[i1] = -a1
            elif op == p.QMicroOp.H:
                st[i0] = (a0 + a1) * inv_sqrt2
                st[i1] = (a0 - a1) * inv_sqrt2
            elif op == p.QMicroOp.S:
                st[i1] = complex(-a1.imag, a1.real)
            elif op == p.QMicroOp.SDG:
                st[i1] = complex(a1.imag, -a1.real)
            elif op == p.QMicroOp.T:
                st[i1] = a1 * cmath.exp(1j * math.pi / 4.0)
            elif op == p.QMicroOp.TDG:
                st[i1] = a1 * cmath.exp(-1j * math.pi / 4.0)
    return st


def reduced_bloch(amps: list[complex], n_qubits: int, q: int) -> dict:
    tmask = 1 << q
    r00 = 0.0
    r11 = 0.0
    r01 = 0j
    for i0 in range(len(amps)):
        if i0 & tmask:
            continue
        a0 = amps[i0]
        a1 = amps[i0 | tmask]
        r00 += a0.real * a0.real + a0.imag * a0.imag
        r11 += a1.real * a1.real + a1.imag * a1.imag
        r01 += a0 * a1.conjugate()
    tot = r00 + r11
    if tot > 1e-12:
        r00 /= tot
        r11 /= tot
        r01 /= tot
    rx = 2.0 * r01.real
    ry = -2.0 * r01.imag
    rz = r00 - r11
    purity = r00 * r00 + r11 * r11 + 2.0 * (r01.real * r01.real + r01.imag * r01.imag)
    return {
        "qubit": q,
        "x": round(rx, 4),
        "y": round(ry, 4),
        "z": round(rz, 4),
        "p0": round(r00, 4),
        "p1": round(r11, 4),
        "purity": round(purity, 4),
        "entangled": purity < 0.99,
    }


def _hex_head(buf: bytes, limit: int = 24) -> str:
    h = buf[:limit].hex(" ").upper()
    return f"{h} ..." if len(buf) > limit else h


def _sample_shots(probs: list[float], shots: int, seed: int) -> list[int]:
    if shots <= 0 or not probs:
        return [0] * len(probs)
    tot = sum(probs)
    if tot <= 0:
        return [0] * len(probs)
    rng = random.Random(seed)
    cdf = []
    acc = 0.0
    for pr in probs:
        acc += pr / tot
        cdf.append(acc)
    cdf[-1] = 1.0
    counts = [0] * len(probs)
    for _ in range(shots):
        idx = bisect.bisect_right(cdf, rng.random())
        counts[min(idx, len(counts) - 1)] += 1
    return counts


def _fmt_i16_hex(v: int) -> str:
    return f"0x{(v & 0xFFFF):04X}"


class ShrikeSession:
    def __init__(self, port: str | None) -> None:
        self._port_arg = port
        self._lock = threading.RLock()
        self._ser = None
        self._verified = False
        self._seq = 1
        self._trace: deque[dict] = deque(maxlen=60)
        self._tx_count = 0

    def _ensure_open(self):
        if self._ser is not None and self._ser.is_open:
            return self._ser
        port = choose_port(self._port_arg)
        try:
            self._ser = cli._open_port(port, 115200, exclusive=True)
        except OSError as exc:
            raise RuntimeError("Cannot open UART. Close other Studio tabs and serial monitors, then retry.") from exc
        self._verified = False
        return self._ser

    def _disconnect(self):
        self._verified = False
        device, self._ser = self._ser, None
        if device is not None:
            device.close()
            self._trace.clear()

    def identify(self):
        """Check each open port once with a known two-wire FPGA circuit."""
        with self._lock:
            try:
                op, rsp, trace = self.xfer(p.HostOpcode.DEV_HELLO)
                if op != p.HostOpcode.DEV_HELLO or len(rsp) != 7:
                    raise RuntimeError("Did not receive an SQC-1 firmware response.")
                ver, pers, status, free = struct.unpack("<BBBI", rsp)
                if ver != p.HOST_PROTO_VERSION or status or not 0 < free <= 512 * 1024:
                    raise RuntimeError("Unexpected firmware. Install SQC-1 for Shrike-Fi.")
                if pers not in (0x51, 0x50):
                    raise RuntimeError("No supported FPGA image. Install the complete firmware kit.")
                if not self._verified:
                    if pers != 0x51:
                        self.ensure_personality(0x51)
                        pers = 0x51
                    bell = bytes([0, 2, 2]) + p.pack_uop32(4, 0, 0, 0) + p.pack_uop32(1, 1, 0, 1)
                    op, state, _ = self.xfer(p.HostOpcode.Q_RUN_V2, bell)
                    expected = struct.pack("<BB8h", 0, 0, 0, 11585, 0, 0, 0, 0, 0, 11585)
                    if op != p.HostOpcode.Q_RUN_V2 or state != expected:
                        raise RuntimeError("Shrike-Fi FPGA self-test failed. Check the SQC-1 firmware and images.")
                    op, metrics, _ = self.xfer(p.HostOpcode.Q_GET_METRICS)
                    if (op != p.HostOpcode.Q_GET_METRICS or len(metrics) != 24 or
                            metrics[:4] != bytes([0, 0, 2, 0]) or not any(metrics[4:8])):
                        raise RuntimeError("Missing Shrike-Fi FPGA timing data. Check the firmware kit.")
                    self._verified = True
                return ver, pers, status, free, trace
            except Exception:
                self._disconnect()
                raise

    def _raw_xfer(self, ser, seq: int, op: int, payload: bytes) -> tuple[int, int, bytes, bytes, bytes]:
        frame = p.encode_packet(seq, op, payload)
        # Recompute raw header+body+crc for readable wire trace
        hdr = struct.pack("<HBBBH", p.HOST_FRAME_MAGIC, p.HOST_PROTO_VERSION, seq & 0xFF, op & 0xFF, len(payload))
        body = hdr + payload
        raw_tx = body + struct.pack("<H", p.crc16_ccitt(body))
        # Retry only HELLO (boot chatter). Never replay a long-running job.
        attempts = 2 if op == p.HostOpcode.DEV_HELLO else 1
        for attempt in range(attempts):
            ser.write(b"\x00" + frame)
            for _ in range(16):
                rx_cobs = ser.read_until(b"\x00")
                if not rx_cobs.endswith(b"\x00"):
                    break
                if len(rx_cobs) > 1:
                    try:
                        pkt = p.cobs_decode(rx_cobs[:-1])
                        if len(pkt) < 9:
                            continue
                        magic, ver, rseq, rop, length = struct.unpack("<HBBBH", pkt[:7])
                        if magic != p.HOST_FRAME_MAGIC or ver != p.HOST_PROTO_VERSION or len(pkt) != 9 + length:
                            continue
                        (rx_crc,) = struct.unpack("<H", pkt[7 + length : 9 + length])
                        if rseq != seq or rop not in (op, p.HostOpcode.ERR_RSP):
                            continue
                        if rx_crc != p.crc16_ccitt(pkt[: 7 + length]):
                            continue
                        return rseq, rop, pkt[7 : 7 + length], raw_tx, pkt
                    except ValueError:
                        continue
            if attempt + 1 < attempts:
                time.sleep(1.2)
                ser.reset_input_buffer()
        raise TimeoutError("No SQC-1 reply. Check the UART cable and firmware, then press RESET once.")

    def xfer(self, op: int, payload: bytes = b"") -> tuple[int, bytes, dict]:
        with self._lock:
            self._seq = (self._seq % 250) + 1
            try:
                ser = self._ensure_open()
                ser.timeout = 12.0 if op == p.HostOpcode.PQC_SLHDSA_DEMO else 4.0
                if op == p.HostOpcode.DEV_HELLO:
                    ser.timeout = 1.5
                if op in (p.HostOpcode.Q_RUN_CIRCUIT, p.HostOpcode.Q_RUN_V2) and len(payload) >= 3:
                    ser.timeout += 0.03 * payload[2] * (1 << max(0, payload[1] - 9))
                t0 = time.perf_counter()
                rseq, rx_op, rsp, raw_tx, raw_rx = self._raw_xfer(ser, self._seq, op, payload)
                rtt_ms = (time.perf_counter() - t0) * 1000.0
                self._tx_count += 1
                entry = {
                    "id": self._tx_count,
                    "ts": time.strftime("%H:%M:%S"),
                    "port": ser.port,
                    "seq": rseq,
                    "op": OP_NAMES.get(int(op), f"0x{int(op):02X}"),
                    "rsp_op": OP_NAMES.get(int(rx_op), f"0x{int(rx_op):02X}"),
                    "tx_len": len(raw_tx),
                    "rx_len": len(raw_rx),
                    "tx_hex": _hex_head(raw_tx, 20),
                    "rx_hex": _hex_head(raw_rx, 20),
                    "crc_tx": f"0x{raw_tx[-2:].hex().upper()}",
                    "crc_rx": f"0x{raw_rx[-2:].hex().upper()}",
                    "rtt_ms": round(rtt_ms, 2),
                }
                self._trace.appendleft(entry)
                return rx_op, rsp, entry
            except Exception:
                self._disconnect()
                raise

    def recent_trace(self, limit: int = 20) -> list[dict]:
        with self._lock:
            return list(self._trace)[:limit]

    def ensure_personality(self, pers: int) -> list[dict]:
        entries = []
        op, rsp, tr = self.xfer(p.HostOpcode.DEV_HELLO)
        entries.append(tr)
        if op != p.HostOpcode.ERR_RSP and len(rsp) >= 2 and rsp[1] == pers:
            return entries
        lop, lrsp, ltr = self.xfer(p.HostOpcode.DEV_LOAD_FPGA, bytes([pers]))
        entries.append(ltr)
        if lop == p.HostOpcode.ERR_RSP or len(lrsp) != 6 or lrsp[:2] != bytes([0, pers]):
            raise RuntimeError(f"Failed to load FPGA personality 0x{pers:02X} (reply={lrsp[:2].hex()})")
        return entries

    def read_chunked_state(self, n_qubits: int, backend: int) -> tuple[list[tuple[int, int]], list[dict]]:
        total = 1 << n_qubits
        raw_pairs: list[tuple[int, int]] = []
        entries: list[dict] = []
        off = 0
        while off < total:
            cnt = min(512, total - off)
            op, rsp, tr = self.xfer(p.HostOpcode.Q_READ_RESULTS, struct.pack("<HH", off, cnt))
            entries.append(tr)
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"Q_READ_RESULTS error code={rsp[0]}")
            expected = struct.pack("<BBHH", 0, backend, off, cnt)
            if len(rsp) != 6 + cnt * 4 or rsp[:6] != expected:
                raise RuntimeError(f"Unexpected state chunk at offset {off}")
            for i in range(cnt):
                im_i, re_i = struct.unpack_from("<hh", rsp, 6 + 4 * i)
                raw_pairs.append((re_i, im_i))
            off += cnt
        return raw_pairs, entries

    def port_name(self) -> str | None:
        if self._ser is not None:
            return self._ser.port
        return self._port_arg


SESSION: ShrikeSession


def run_bb84(bits: int, eve_rate: float, seed: int) -> dict:
    rng = random.Random(seed)
    match = 0
    errors = 0
    sample_rows = []
    for i in range(bits):
        a_bit = rng.randint(0, 1)
        a_bas = rng.randint(0, 1)
        b_bas = rng.randint(0, 1)
        eve = rng.random() < eve_rate
        if eve:
            e_bas = rng.randint(0, 1)
            tx_bit = a_bit if e_bas == a_bas else rng.randint(0, 1)
            b_bit = tx_bit if b_bas == e_bas else rng.randint(0, 1)
        else:
            b_bit = a_bit if b_bas == a_bas else rng.randint(0, 1)
        sifted = (a_bas == b_bas)
        if sifted:
            match += 1
            if a_bit != b_bit:
                errors += 1
        if i < 16:
            sample_rows.append({
                "a_bit": a_bit, "a_bas": "X" if a_bas else "Z", "eve": eve,
                "b_bas": "X" if b_bas else "Z", "b_bit": b_bit, "sifted": sifted,
                "err": sifted and (a_bit != b_bit),
            })
    qber = (errors / match * 100.0) if match else 0.0
    return {
        "origin": "MATH_SIM",
        "bits": bits, "sifted": match, "errors": errors,
        "qber_pct": round(qber, 2),
        "eve_detected": qber > 11.0,
        "sample": sample_rows,
    }


def run_chsh(shots_per_setting: int, seed: int) -> dict:
    rng = random.Random(seed)
    settings = [
        ("Z, +π/4", 0.0, math.pi / 4),
        ("Z, −π/4", 0.0, -math.pi / 4),
        ("X, +π/4", math.pi / 2, math.pi / 4),
        ("X, −π/4", math.pi / 2, -math.pi / 4),
    ]
    corrs = []
    for label, a, b in settings:
        e_ideal = math.cos(a - b)
        p_same = 0.5 * (1.0 + e_ideal)
        same = sum(1 for _ in range(shots_per_setting) if rng.random() < p_same)
        e_meas = (2.0 * same - shots_per_setting) / shots_per_setting
        corrs.append({"label": label, "E_meas": round(e_meas, 4), "E_ideal": round(e_ideal, 4)})
    s_val = abs(corrs[0]["E_meas"] + corrs[1]["E_meas"] + corrs[2]["E_meas"] - corrs[3]["E_meas"])
    return {
        "origin": "MATH_SIM",
        "S": round(s_val, 4),
        "classical_bound": 2.0,
        "tsirelson_bound": round(2 * math.sqrt(2), 4),
        "violated": s_val > 2.0,
        "settings": corrs,
    }


def run_teleport(state_choice: str, seed: int) -> dict:
    prep = {
        "0": [],
        "1": [{"op": 1, "target": 0}],
        "+": [{"op": 4, "target": 0}],
        "-": [{"op": 1, "target": 0}, {"op": 4, "target": 0}],
        "i+": [{"op": 4, "target": 0}, {"op": 5, "target": 0}],
        "T+": [{"op": 4, "target": 0}, {"op": 7, "target": 0}],
    }.get(state_choice, [{"op": 4, "target": 0}])
    pre_amps = sim_f64_state(3, prep + [
        {"op": 4, "target": 1}, {"op": 1, "target": 2, "ctrl": 2},
        {"op": 1, "target": 1, "ctrl": 1}, {"op": 4, "target": 0},
    ])
    rng = random.Random(seed)
    outcomes = [(i & 3, abs(pre_amps[i]) ** 2) for i in range(8)]
    m_probs = [sum(pr for m, pr in outcomes if m == k) for k in range(4)]
    cdf = 0.0
    r = rng.random()
    meas = 0
    for k, pr in enumerate(m_probs):
        cdf += pr
        if r <= cdf:
            meas = k
            break
    m0 = meas & 1
    m1 = (meas >> 1) & 1
    a0, a1 = pre_amps[meas], pre_amps[meas | 4]
    norm = math.sqrt(abs(a0) ** 2 + abs(a1) ** 2) or 1.0
    b0, b1 = a0 / norm, a1 / norm
    if m1:
        b0, b1 = b1, b0
    if m0:
        b1 = -b1
    orig = sim_f64_state(1, prep)
    fid = abs(orig[0].conjugate() * b0 + orig[1].conjugate() * b1) ** 2
    return {
        "origin": "MATH_SIM",
        "input_state": state_choice,
        "alice_m0": m0,
        "alice_m1": m1,
        "bob_applied": (("X " if m1 else "") + ("Z" if m0 else "")).strip() or "I",
        "fidelity": round(fid, 6),
        "bob_bloch": reduced_bloch([b0, b1], 1, 0),
        "orig_bloch": reduced_bloch(orig, 1, 0),
    }


def readout_distribution(probs, n, rate):
    """Independent symmetric readout errors. Amplitudes and tomography stay ideal."""
    total = sum(probs)
    if not total > 0:
        raise RuntimeError("Empty state returned")
    out = [pr / total for pr in probs]
    if rate:
        for q in range(n):
            bit = 1 << q
            for i in range(len(out)):
                if not i & bit:
                    a, b = out[i], out[i | bit]
                    out[i], out[i | bit] = a + rate * (b-a), b + rate * (a-b)
    return out


def _exec_quantum_on_backend(backend_name, n_qubits, uops, shots, seed, noise=0., *, capture=None):
    p.validate_circuit(n_qubits, uops)
    if backend_name not in ("host", "fpga", "esp32", "tiled"):
        raise ValueError("Unknown backend")
    if not 0 <= noise <= 0.5 or not 1 <= shots <= 8192:
        raise ValueError("Invalid noise or shots")
    t0 = time.perf_counter()
    ref_amps = sim_f64_state(n_qubits, uops)
    metrics = {"fpga_cycles": 0, "fpga_us": 0, "spi_us": 0, "total_us": 0, "tile_ops": 0}
    wire_trace: list[dict] = []

    if backend_name == "host":
        raw_pairs = [(int(round(a.real * 16384)), int(round(a.imag * 16384))) for a in ref_amps]
        hw_amps = ref_amps
        used_backend = "HOST_F64"
        origin = "HOST_SIM"
        pers = None
    else:
        be_map = {
            "fpga": p.QuantumBackend.FPGA_RESIDENT,
            "tiled": p.QuantumBackend.FPGA_TILED,
            "esp32": p.QuantumBackend.ESP32_SW,
        }
        be = be_map.get(backend_name, p.QuantumBackend.FPGA_RESIDENT)
        if n_qubits > 9 and be == p.QuantumBackend.FPGA_RESIDENT:
            be = p.QuantumBackend.FPGA_TILED

        if n_qubits <= 9 and be == p.QuantumBackend.FPGA_TILED:
            be = p.QuantumBackend.FPGA_RESIDENT
        packed = b"".join(
            p.pack_uop32(int(u["op"]), int(u.get("target", 0)), int(u.get("swap", 0)), int(u.get("ctrl", 0)))
            for u in uops
        )
        payload = bytes([be, n_qubits, len(uops)]) + packed

        if be in (p.QuantumBackend.FPGA_RESIDENT, p.QuantumBackend.FPGA_TILED):
            wire_trace.extend(SESSION.ensure_personality(p.FpgaPersonality.QUANTUM))
            pers = 0x51
        else:
            pers = None

        op, rsp, tr = SESSION.xfer(p.HostOpcode.Q_RUN_V2, payload)
        wire_trace.append(tr)
        if op == p.HostOpcode.ERR_RSP:
            raise RuntimeError(f"Firmware rejected Q_RUN_V2 (status {rsp[0]}). Check firmware version and qubit limit.")

        expected_len = 2 + (4 << n_qubits) if n_qubits <= 9 else 2
        if len(rsp) != expected_len or rsp[:2] != bytes([0, be]):
            raise RuntimeError("Incorrect backend or state length")
        used_backend = {0: "FPGA_RESIDENT", 1: "FPGA_TILED", 2: "ESP32_SW"}.get(rsp[1], "UNKNOWN")
        origin = "SLG47910_FPGA" if rsp[1] in (0, 1) else "ESP32_CPU"

        if n_qubits <= 9:
            count = 1 << n_qubits
            raw_pairs = []
            for i in range(count):
                im_i, re_i = struct.unpack_from("<hh", rsp, 2 + 4 * i)
                raw_pairs.append((re_i, im_i))
        else:
            raw_pairs, chunk_tr = SESSION.read_chunked_state(n_qubits, be)
            wire_trace.extend(chunk_tr)

        hw_amps = [complex(r / 16384.0, im / 16384.0) for (r, im) in raw_pairs]
        mop, mrsp, mtr = SESSION.xfer(p.HostOpcode.Q_GET_METRICS)
        wire_trace.append(mtr)
        if (mop != p.HostOpcode.Q_GET_METRICS or len(mrsp) != 24
                or mrsp[:4] != bytes([0, be, n_qubits, 0])):
            raise RuntimeError("Missing or inconsistent metrics, or arithmetic overflow")
        _, _, _, _, f_cyc, f_us, s_us, tot_us, t_ops = struct.unpack("<BBBBIIIII", mrsp[:24])
        metrics = {
            "fpga_cycles": f_cyc,
            "fpga_us": f_us,
            "spi_us": s_us,
            "total_us": tot_us,
            "tile_ops": t_ops,
        }

    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    probs = [a.real * a.real + a.imag * a.imag for a in hw_amps]
    norm = sum(probs)
    max_err = max(abs(a - b) for a, b in zip(hw_amps, ref_amps))
    if capture is not None:
        capture.extend(raw_pairs)
    distribution = readout_distribution(probs, n_qubits, noise)
    counts = _sample_shots(distribution, shots, seed)
    bloch_all = [reduced_bloch(hw_amps, n_qubits, q) for q in range(n_qubits)]

    indexed = list(range(len(hw_amps)))
    if len(indexed) > 64:
        indexed.sort(key=lambda i: distribution[i], reverse=True)
        indexed = sorted(indexed[:64])

    return {
        "origin": origin,
        "backend": used_backend,
        "personality": pers,
        "port": SESSION.port_name() if backend_name != "host" else None,
        "n_qubits": n_qubits,
        "n_gates": len(uops),
        "seed": seed, "total_shots": shots, "noise": noise,
        "distribution": distribution,
        "other_shots": shots - sum(counts[i] for i in indexed),
        "other_prob": max(0, 1 - sum(distribution[i] for i in indexed)),
        "active_states": sum(pr > 1e-15 for pr in probs),
        "elapsed_ms": round(elapsed_ms, 2),
        "metrics": metrics,
        "norm": round(norm, 6),
        "max_err": round(max_err, 6),
        "bloch_all": bloch_all,
        "analysis": explain_quantum_result(n_qubits, uops, probs, bloch_all, max_err, origin),
        "wire_trace": wire_trace,
        "states": [
            {
                "idx": i,
                "label": f"|{i:0{n_qubits}b}⟩",
                "re": round(hw_amps[i].real, 5),
                "im": round(hw_amps[i].imag, 5),
                "re_raw": raw_pairs[i][0],
                "im_raw": raw_pairs[i][1],
                "re_hex": _fmt_i16_hex(raw_pairs[i][0]),
                "im_hex": _fmt_i16_hex(raw_pairs[i][1]),
                "prob": distribution[i], "ideal_prob": probs[i],
                "ref_prob": round(abs(ref_amps[i]) ** 2, 5),
                "phase_deg": round(math.degrees(cmath.phase(hw_amps[i])) if probs[i] > 1e-8 else 0.0, 1),
                "shots": counts[i],
            }
            for i in indexed
        ],
        "truncated": len(hw_amps) > 64,
        "total_states": len(hw_amps),
    }


def verify_quantum(n, uops):
    fpga, cpu = [], []
    hw = _exec_quantum_on_backend("fpga", n, uops, 1, 42, capture=fpga)
    sw = _exec_quantum_on_backend("esp32", n, uops, 1, 42, capture=cpu)
    if len(fpga) != 1 << n or len(cpu) != len(fpga):
        raise RuntimeError("Incomplete verification readback")
    errors = [i for i in range(len(fpga)) if fpga[i] != cpu[i]]

    def row(i):
        def pair(val):
            return ",".join(_fmt_i16_hex(x) for x in val)
        return dict(idx=i, label=f"|{i:0{n}b}⟩", fpga=pair(fpga[i]), esp32=pair(cpu[i]))

    return dict(bit_exact_fpga_vs_esp32=not errors, checked=len(fpga), mismatches=len(errors),
                first_difference=row(errors[0]) if errors else None, n_qubits=n,
                fpga_max_err_vs_f64=hw["max_err"], fpga_cycles=hw["metrics"]["fpga_cycles"],
                fpga_us=hw["metrics"]["fpga_us"], esp32_us=sw["metrics"]["total_us"],
                sample_amps=[row(i) for i in range(min(len(cpu), 8))],
                wire_trace=hw["wire_trace"] + sw["wire_trace"])


class StudioHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt: str, *args) -> None:
        return

    def _send_json(self, code: int, obj: dict) -> None:
        body = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        if self.path.partition("?")[0] in ("/", "/index.html"):
            data = HTML_PATH.read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if self.path in ("/shrike-back.png", "/vicharak.png"):
            data = (HTML_PATH.parent / self.path[1:]).read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if self.path in ("/engine.js", "/workbench.js", "/guide.js", "/workbench.css", "/serial.js", "/board.js", "/vendor/sha3.min.js"):
            data = (HTML_PATH.parent / self.path[1:]).read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/css" if self.path.endswith(".css") else "text/javascript")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if self.path == "/api/hello":
            try:
                ver, pers, status, free_sram, tr = SESSION.identify()
                self._send_json(HTTPStatus.OK, {
                    "connected": True,
                    "board": "Vicharak Shrike-Fi",
                    "mcu": "ESP32-S3FN8",
                    "fpga_chip": "Renesas SLG47910",
                    "port": SESSION.port_name(),
                    "proto": ver,
                    "fpga": pers,
                    "fpga_name": PERS_NAMES.get(pers, f"0x{pers:02X}"),
                    "status": status,
                    "free_sram": free_sram,
                    "free_internal_sram": free_sram,
                    "mcu_sram_total_kb": 512,
                    "mcu_dram_pool_kb": 320,
                    "mcu_psram_mb": 0,
                    "mcu_flash_mb": 8,
                    "fpga_bram_bytes": 4096,
                    "fpga_lutram_bytes": 640,
                    "wire_trace": [tr],
                })
            except Exception as exc:
                self._send_json(HTTPStatus.OK, {
                    "connected": False,
                    "port": SESSION.port_name(),
                    "error": str(exc),
                })
            return

        if self.path == "/api/trace":
            self._send_json(HTTPStatus.OK, {"trace": SESSION.recent_trace(30)})
            return

        self.send_error(HTTPStatus.NOT_FOUND)

    def do_POST(self) -> None:
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 <= length <= 65536:
                raise ValueError("Invalid request size")
            req = json.loads(self.rfile.read(length) or b"{}")
            if not isinstance(req, dict):
                raise ValueError("Expected a JSON object")
            if self.path.startswith("/api/quantum/") and req.get("backend", "fpga") not in ("fpga", "esp32", "tiled"):
                raise ValueError("Choose an FPGA or ESP32 engine.")
            if self.path.startswith("/api/quantum/") and req.get("n_qubits", 2) > 12:
                raise ValueError("Studio supports up to 12 qubits.")
            # Hold the board for the entire job, including the connection check.
            with SESSION._lock:
                try:
                    SESSION.identify()
                except Exception as exc:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc), "connected": False})
                    return
                self._dispatch(req)
        except (ValueError, TypeError, KeyError, OverflowError) as exc:
            self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})

    def _dispatch(self, req):
        if self.path == "/api/quantum/qiskit":
            from qiskit_bridge import compare_isolated
            n, ops = req.get("n_qubits"), req.get("uops")
            p.validate_circuit(n, ops)
            try:
                self._send_json(HTTPStatus.OK, compare_isolated(n, ops))
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/load":
            pers = p.FpgaPersonality.QUANTUM if req.get("personality", "quantum") == "quantum" else p.FpgaPersonality.MLKEM
            try:
                op, rsp, tr = SESSION.xfer(p.HostOpcode.DEV_LOAD_FPGA, bytes([pers]))
                if op == p.HostOpcode.ERR_RSP:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"FPGA load error code={rsp[0]}", "wire_trace": [tr]})
                    return
                status, loaded_pers, load_ms = struct.unpack("<BBI", rsp)
                self._send_json(HTTPStatus.OK, {
                    "status": status,
                    "fpga": loaded_pers,
                    "fpga_name": PERS_NAMES.get(loaded_pers, f"0x{loaded_pers:02X}"),
                    "load_ms": load_ms,
                    "wire_trace": [tr],
                })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/hw/pulse":
            # Runs a real 9-qubit burst on SLG47910 so GPIO16 busy LED pulses visibly and proves hardware cycles
            try:
                trace = SESSION.ensure_personality(p.FpgaPersonality.QUANTUM)
                uops = [{"op": 4, "target": q, "ctrl": 0} for q in range(9)] * 4
                packed = b"".join(p.pack_uop24(u["op"], u["target"], 0, 0) for u in uops)
                total_cyc = 0
                t0 = time.perf_counter()
                for _ in range(4):
                    op, rsp, tr = SESSION.xfer(p.HostOpcode.Q_RUN_CIRCUIT, bytes([0, 9, len(uops)]) + packed)
                    trace.append(tr)
                    if op == p.HostOpcode.ERR_RSP:
                        raise RuntimeError(f"Pulse failed (code={rsp[0]})")
                    mop, mrsp, mtr = SESSION.xfer(p.HostOpcode.Q_GET_METRICS)
                    trace.append(mtr)
                    if mop != p.HostOpcode.ERR_RSP and len(mrsp) >= 24:
                        total_cyc += struct.unpack_from("<I", mrsp, 4)[0]
                self._send_json(HTTPStatus.OK, {
                    "ok": True,
                    "fpga_cycles": total_cyc,
                    "elapsed_ms": round((time.perf_counter() - t0) * 1000.0, 2),
                    "port": SESSION.port_name(),
                    "wire_trace": trace[-6:],
                })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path in ("/api/quantum/run", "/api/quantum/verify"):
            n = req.get("n_qubits", 2)
            uops = req.get("uops", [])
            p.validate_circuit(n, uops)
            seed = int(req.get("seed", time.time_ns() & 0xffffffff))
            try:
                if self.path.endswith("/verify"):
                    result = verify_quantum(n, uops)
                else:
                    result = _exec_quantum_on_backend(req.get("backend", "fpga"), n, uops,
                                                       int(req.get("shots", 1024)), seed,
                                                       float(req.get("noise", 0)))
                self._send_json(HTTPStatus.OK, result)
            except ValueError:
                raise
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/protocols/run":
            kind = req.get("kind", "teleport")
            if kind == "bb84":
                res = run_bb84(int(req.get("bits", 256)), float(req.get("eve_rate", 0.0)), int(req.get("seed", int(time.time() * 1000) & 0xFFFF)))
            elif kind == "chsh":
                res = run_chsh(int(req.get("shots", 4096)), int(req.get("seed", int(time.time() * 1000) & 0xFFFF)))
            else:
                res = run_teleport(req.get("state", "T+"), int(req.get("seed", int(time.time() * 1000) & 0xFFFF)))
            self._send_json(HTTPStatus.OK, res)
            return

        if self.path == "/api/mlkem/run":
            a_mul = int(req.get("mul", 13))
            b_add = int(req.get("add", 7))
            poly = [(i * a_mul + b_add) % MOD_Q for i in range(256)]
            stages = ref_ntt_stages(poly)
            raw_poly = b"".join(struct.pack("<H", c) for c in poly)
            try:
                wire_trace = SESSION.ensure_personality(p.FpgaPersonality.MLKEM)
                t0 = time.perf_counter()
                op, rsp, tr1 = SESSION.xfer(p.HostOpcode.PQC_MLKEM_NTT, raw_poly)
                wire_trace.append(tr1)
                if op == p.HostOpcode.ERR_RSP:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"ML-KEM NTT error code={rsp[0]}"})
                    return
                ntt_hw = [struct.unpack_from("<H", rsp, 2 + 2 * i)[0] for i in range(256)]
                ntt_mism = sum(1 for x, y in zip(ntt_hw, stages[-1]) if x != y)
                op2, rsp2, tr2 = SESSION.xfer(p.HostOpcode.PQC_MLKEM_INTT, rsp[2:514])
                wire_trace.append(tr2)
                if op2 == p.HostOpcode.ERR_RSP:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"ML-KEM INTT error code={rsp2[0]}"})
                    return
                rt_hw = [struct.unpack_from("<H", rsp2, 2 + 2 * i)[0] for i in range(256)]
                rt_mism = sum(1 for x, y in zip(rt_hw, poly) if x != y)
                self._send_json(HTTPStatus.OK, {
                    "origin": "SLG47910_FPGA",
                    "elapsed_ms": round((time.perf_counter() - t0) * 1000.0, 2),
                    "ntt_mismatches": ntt_mism,
                    "roundtrip_mismatches": rt_mism,
                    "stages": stages,
                    "input": poly,
                    "ntt": ntt_hw,
                    "roundtrip": rt_hw,
                    "wire_trace": wire_trace,
                })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/mlkem/kem":
            param_id = max(0, min(2, int(req.get("param_id", 0))))
            mode = req.get("mode", "compare")  # fpga | esp32 | compare
            flags = (1 if req.get("tamper", True) else 0) | (2 if req.get("raw_kpke", False) else 0)
            noise = max(-1600, min(1600, int(req.get("noise", 0))))
            try:
                if mode not in ("compare", "fpga", "esp32"):
                    raise ValueError("Unknown KEM mode")
                # Same public test inputs for the paired timing experiment only.
                inputs = os.urandom(96) if mode == "compare" else b""

                def call_kem(use_fpga: bool):
                    tr_list = SESSION.ensure_personality(p.FpgaPersonality.MLKEM) if use_fpga else []
                    payload = struct.pack("<BBBh", param_id, 1 if use_fpga else 0, flags, noise) + inputs
                    op, rsp, tr = SESSION.xfer(p.HostOpcode.PQC_MLKEM_KEM, payload)
                    tr_list.append(tr)
                    if op == p.HostOpcode.ERR_RSP:
                        raise RuntimeError(f"KEM error code={rsp[0]}")
                    (status, pid, used_fpga, ss_match, fo_rej, margin,
                     ek_b, dk_b, ct_b, ntt_c, intt_c, fpga_us, spi_us, tot_us) = struct.unpack_from("<BBBBBhHHHIIIII", rsp, 0)
                    if len(rsp) != 155 or (status, pid, used_fpga) != (0, param_id, int(use_fpga)):
                        raise RuntimeError("Unexpected KEM result")
                    return {
                        "param_name": ["ML-KEM-512", "ML-KEM-768", "ML-KEM-1024"][pid],
                        "used_fpga": bool(used_fpga),
                        "ss_match": bool(ss_match),
                        "fo_rejected": bool(fo_rej),
                        "raw_kpke": bool(flags & 2),
                        "noise_margin": margin,
                        "ek_bytes": ek_b, "dk_bytes": dk_b, "ct_bytes": ct_b,
                        "ntt_calls": ntt_c, "intt_calls": intt_c,
                        "fpga_ntt_us": fpga_us, "spi_us": spi_us, "total_us": tot_us,
                        "ss_enc": rsp[33:65].hex(),
                        "ss_dec": rsp[65:97].hex(),
                        "ss_tampered": rsp[97:129].hex(),
                        "ek_preview": rsp[129:145].hex(),
                        "ct_preview": rsp[145:155].hex(),
                    }, tr_list

                trace = []
                if mode == "compare":
                    hw, tr_hw = call_kem(True)
                    sw, tr_sw = call_kem(False)
                    trace = tr_hw + tr_sw
                    self._send_json(HTTPStatus.OK, {
                        "origin": "SLG47910_FPGA", "hw": hw, "sw": sw, "wire_trace": trace,
                        "paired_match": all(hw[k] == sw[k] for k in (
                            "ss_enc", "ss_dec", "ss_tampered", "ek_preview", "ct_preview", "noise_margin"))
                    })
                else:
                    use_fpga = (mode == "fpga")
                    res, trace = call_kem(use_fpga)
                    self._send_json(HTTPStatus.OK, {
                        "origin": "SLG47910_FPGA" if use_fpga else "ESP32_CPU",
                        "hw": res if use_fpga else None,
                        "sw": res if not use_fpga else None,
                        "wire_trace": trace,
                    })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/pqc/hybrid":
            # Real RFC 7748 X25519 + live Shrike-Fi ML-KEM-768 (or 512/1024) Hybrid Handshake
            param_id = max(0, min(2, int(req.get("param_id", 1))))
            eve_quantum = bool(req.get("eve_quantum", True))
            eve_breaks_lattice = bool(req.get("eve_breaks_lattice", False))
            use_fpga = bool(req.get("use_fpga", True))
            try:
                t0 = time.perf_counter()
                alice_priv = os.urandom(32)
                bob_priv = os.urandom(32)
                alice_pub = x25519_public(alice_priv)
                bob_pub = x25519_public(bob_priv)
                ss_x_alice = x25519_scalarmult(alice_priv, bob_pub)
                ss_x_bob = x25519_scalarmult(bob_priv, alice_pub)
                x_ms = (time.perf_counter() - t0) * 1000.0

                tr_list = SESSION.ensure_personality(p.FpgaPersonality.MLKEM) if use_fpga else []
                payload = struct.pack("<BBBh", param_id, 1 if use_fpga else 0, 0, 0)
                op, rsp, tr = SESSION.xfer(p.HostOpcode.PQC_MLKEM_KEM, payload)
                tr_list.append(tr)
                if op == p.HostOpcode.ERR_RSP:
                    raise RuntimeError(f"ML-KEM board error code={rsp[0]}")
                (status, pid, used_fpga, ss_match, _fo_rej, margin,
                 ek_b, dk_b, ct_b, ntt_c, intt_c, fpga_us, spi_us, tot_us) = struct.unpack_from("<BBBBBhHHHIIIII", rsp, 0)
                if len(rsp) != 155 or (status, pid, used_fpga) != (0, param_id, int(use_fpga)):
                    raise RuntimeError("Unexpected hybrid result")
                ss_kem_a = rsp[33:65]
                ss_kem_b = rsp[65:97]
                ct_prev = rsp[145:155].hex()

                comb_a = hashlib.sha3_256(ss_x_alice + ss_kem_a + alice_pub + bob_pub).hexdigest()
                comb_b = hashlib.sha3_256(ss_x_bob + ss_kem_b + alice_pub + bob_pub).hexdigest()

                if comb_a != comb_b or not ss_match:
                    raise RuntimeError("Key agreement failed")
                # Illustrative scenario only.
                x25519_broken = eve_quantum
                mlkem_broken = eve_breaks_lattice
                hybrid_broken = x25519_broken and mlkem_broken
                pname = ["ML-KEM-512", "ML-KEM-768", "ML-KEM-1024"][pid]
                self._send_json(HTTPStatus.OK, {
                    "origin": "SLG47910_FPGA" if used_fpga else "ESP32_CPU",
                    "scheme": f"X25519 + {pname}",
                    "x25519_match": ss_x_alice == ss_x_bob,
                    "mlkem_match": bool(ss_match),
                    "hybrid_match": comb_a == comb_b,
                    "x25519_ms": round(x_ms, 2),
                    "mlkem_ms": round(tot_us / 1000.0, 2),
                    "fpga_ntt_us": fpga_us,
                    "spi_us": spi_us,
                    "client_material_bytes": 32 + ek_b,
                    "server_material_bytes": 32 + ct_b,
                    "x25519_only_bytes": 32,
                    "alice_x_pub": alice_pub[:8].hex(),
                    "bob_x_pub": bob_pub[:8].hex(),
                    "ss_x25519": ss_x_alice[:16].hex() + "...",
                    "ss_mlkem": ss_kem_a[:16].hex() + "...",
                    "ss_hybrid": comb_a,
                    "ct_preview": ct_prev,
                    "ntt_calls": ntt_c,
                    "intt_calls": intt_c,
                    "x25519_safe": not x25519_broken,
                    "mlkem_safe": not mlkem_broken,
                    "hybrid_safe": not hybrid_broken,
                    "analysis": ("Hypothetical scenario only. Both components are assumed compromised."
                                 if hybrid_broken else "Hypothetical scenario only. At least one component is assumed intact."
                                 ) + " This educational exchange models key material only. No TLS connection or attack runs.",
                    "wire_trace": tr_list,
                })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        if self.path == "/api/slhdsa/demo":
            msg = str(req.get("message", "SQC-1 Shrike-Fi HW-SHA256")).encode("utf-8")
            if len(msg) > 200 or not msg:
                raise ValueError("Provide a message of 1–200 UTF-8 bytes")
            try:
                op, rsp, tr = SESSION.xfer(p.HostOpcode.PQC_SLHDSA_DEMO, msg)
                if op == p.HostOpcode.ERR_RSP:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"SLH-DSA error code={rsp[0]}"})
                    return
                if len(rsp) != 79 or rsp[0] != 0:
                    raise RuntimeError("Unexpected SLH-DSA response")
                (status, v_ok, t_rej, sig_b, pk_b, sk_b, kg_ms, sg_ms, vf_ms,
                 sha_s, sha_v) = struct.unpack_from("<BBBIHHIIIII", rsp, 0)
                self._send_json(HTTPStatus.OK, {
                    "origin": "ESP32_HW_SHA256",
                    "alg": "SLH-DSA-SHA2-128f (FIPS 205)",
                    "verify_ok": bool(v_ok),
                    "tamper_rejected": bool(t_rej),
                    "sig_bytes": sig_b, "pk_bytes": pk_b, "sk_bytes": sk_b,
                    "keygen_ms": kg_ms, "sign_ms": sg_ms, "verify_ms": vf_ms,
                    "sha_calls_sign": sha_s, "sha_calls_verify": sha_v,
                    "pk_hex": rsp[31:63].hex(),
                    "sig_preview": rsp[63:79].hex(),
                    "wire_trace": [tr],
                })
            except Exception as exc:
                self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
            return

        self.send_error(HTTPStatus.NOT_FOUND)


def main() -> int:
    ap = argparse.ArgumentParser(description="SQC-1 Studio v2 Local Companion Server")
    ap.add_argument("--port", default=None, help="Serial device path (auto-detected if omitted)")
    ap.add_argument("--http-port", type=int, default=8765)
    ap.add_argument("--host", default="127.0.0.1")
    args = ap.parse_args()

    global SESSION
    SESSION = ShrikeSession(args.port)
    server = ThreadingHTTPServer((args.host, args.http_port), StudioHandler)
    print(f"SQC-1 Studio v2 running at http://{args.host}:{args.http_port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        SESSION._disconnect()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
