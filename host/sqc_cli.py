#!/usr/bin/env python3
"""SQC-1 Host CLI: talks to Shrike-Fi over USB CDC or runs local Q2.14 / ML-KEM loopback checks."""
import argparse
import glob
import struct
import sys
from pathlib import Path

import sqc_proto as p


def find_ports() -> list[str]:
    candidates = []
    for pat in (
        "/dev/cu.usbserial*",
        "/dev/cu.usbmodem*",
        "/dev/cu.wchusbserial*",
        "/dev/cu.SLAB*",
        "/dev/ttyACM*",
        "/dev/ttyUSB*",
    ):
        candidates.extend(sorted(glob.glob(pat)))
    return candidates


def _open_port(port: str, baud: int, *, exclusive=None):
    import time
    import serial  # pyserial

    ser = serial.Serial(exclusive=exclusive)
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 4.0
    ser.dtr = False
    ser.rts = False
    ser.open()
    # Opening CH9102 UART on macOS can pulse DTR/RTS and reboot ESP32-S3; allow boot if reset occurs.
    time.sleep(0.05)
    ser.reset_input_buffer()
    return ser


def xfer_on(ser, seq: int, op: int, payload: bytes = b"") -> tuple[int, int, bytes]:
    import time

    frame = p.encode_packet(seq, op, payload)
    attempts = 2 if op == p.HostOpcode.DEV_HELLO else 1
    for attempt in range(attempts):
        ser.write(b"\x00" + frame)
        for _ in range(12):
            raw = ser.read_until(b"\x00")
            if not raw.endswith(b"\x00"):
                break
            if len(raw) > 1:
                try:
                    decoded = p.decode_packet(raw)
                    if decoded[0] == seq and decoded[1] in (op, p.HostOpcode.ERR_RSP):
                        return decoded
                except ValueError:
                    continue
        if attempt + 1 < attempts:
            time.sleep(1.2)
            ser.reset_input_buffer()
    raise TimeoutError(f"No valid COBS reply from {ser.port}")


def xfer_packet(port: str, seq: int, op: int, payload: bytes = b"", baud: int = 115200) -> tuple[int, int, bytes]:
    ser = _open_port(port, baud)
    try:
        return xfer_on(ser, seq, op, payload)
    finally:
        ser.close()


def build_bell_uops() -> bytes:
    return b"".join([
        p.pack_uop24(p.QMicroOp.H, 0),
        p.pack_uop24(p.QMicroOp.X, 1, ctrl_mask=0b1),
    ])


def build_ghz3_uops() -> bytes:
    return b"".join([
        p.pack_uop24(p.QMicroOp.H, 0),
        p.pack_uop24(p.QMicroOp.X, 1, ctrl_mask=0b1),
        p.pack_uop24(p.QMicroOp.X, 2, ctrl_mask=0b10),
    ])


def print_state(state_bytes: bytes) -> None:
    count = len(state_bytes) // 4
    n_qubits = (count - 1).bit_length()
    for i in range(count):
        im, re = struct.unpack_from("<hh", state_bytes, i * 4)
        rf, imf = re / 16384.0, im / 16384.0
        prob = rf * rf + imf * imf
        if prob > 1e-6:
            print(f"  |{i:0{n_qubits}b}> : ({rf:+.5f}, {imf:+.5f}i)  P={prob:.5f}")


def check_ghz(reply, n):
    expected = [11585] + [0] * ((1 << n) - 2) + [11585]
    if reply != bytes([0, p.QuantumBackend.FPGA_RESIDENT]) + b"".join(
            struct.pack("<hh", 0, real) for real in expected):
        raise RuntimeError(f"Incorrect {n}-qubit GHZ state or backend")


def main() -> int:
    ap = argparse.ArgumentParser(description="SQC-1 Host CLI")
    ap.add_argument("--port", default=None, help="Serial device (auto-detected if omitted)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ports", help="List detected USB serial ports")
    sub.add_parser("hello", help="Query Shrike-Fi firmware & FPGA status")
    load_p = sub.add_parser("load", help="Switch FPGA bitstream personality")
    load_p.add_argument("personality", choices=["quantum", "mlkem"])
    bell_p = sub.add_parser("bell", help="Run 2-qubit Bell pair circuit on Shrike-Fi")
    bell_p.add_argument("--backend", choices=["fpga", "esp32"], default="fpga")
    sub.add_parser("mlkem", help="Run FPGA ML-KEM NTT->INTT roundtrip verification")
    sub.add_parser("selftest", help="Run full live hardware suite over one persistent UART session")

    args = ap.parse_args()
    if args.cmd == "ports":
        ports = find_ports()
        print("Detected ports:" if ports else "No USB serial devices detected.")
        for port in ports:
            print(" ", port)
        return 0

    ports = find_ports()
    if not args.port and len(ports) > 1:
        ap.error("Multiple serial devices. Choose one with --port.")
    port = args.port or (ports[0] if ports else None)
    if not port:
        print("Error: no Shrike-Fi USB serial device found. Pass --port or check cable/port.", file=sys.stderr)
        return 1

    if args.cmd == "hello":
        _, op, rsp = xfer_packet(port, 1, p.HostOpcode.DEV_HELLO)
        ver, pers, status, free_sram = struct.unpack("<BBBI", rsp)
        print(f"Connected {port}: proto=v{ver}, fpga=0x{pers:02X}, status={status}, free_sram={free_sram} B")
    elif args.cmd == "load":
        pers = p.FpgaPersonality.QUANTUM if args.personality == "quantum" else p.FpgaPersonality.MLKEM
        _, op, rsp = xfer_packet(port, 2, p.HostOpcode.DEV_LOAD_FPGA, bytes([pers]))
        if op == p.HostOpcode.ERR_RSP:
            print(f"FPGA load error code={rsp[0]}")
            return 1
        status, loaded_pers, ms = struct.unpack("<BBI", rsp)
        print(f"Loaded personality 0x{loaded_pers:02X} in {ms} ms (status={status})")
    elif args.cmd == "bell":
        backend = p.QuantumBackend.FPGA_RESIDENT if args.backend == "fpga" else p.QuantumBackend.ESP32_SW
        uops = build_bell_uops()
        payload = bytes([backend, 2, 2]) + uops
        _, op, rsp = xfer_packet(port, 3, p.HostOpcode.Q_RUN_CIRCUIT, payload)
        if op == p.HostOpcode.ERR_RSP:
            print(f"Run error code={rsp[0]}")
            return 1
        print(f"Bell state from backend={rsp[1]}:")
        print_state(rsp[2:])
    elif args.cmd == "mlkem":
        _, op, rsp = xfer_packet(port, 4, p.HostOpcode.PQC_MLKEM_DEMO)
        if op == p.HostOpcode.ERR_RSP:
            print(f"ML-KEM error code={rsp[0]}")
            return 1
        status, mism, us = struct.unpack("<BHI", rsp)
        print(f"ML-KEM NTT->INTT hardware roundtrip: status={status}, mismatches={mism}/256, elapsed={us} us")
        return 0 if mism == 0 else 1
    elif args.cmd == "selftest":
        ser = _open_port(port, 115200)
        try:
            _, _, rsp = xfer_on(ser, 1, p.HostOpcode.DEV_HELLO)
            ver, pers, status, free_sram = struct.unpack("<BBBI", rsp)
            if pers != p.FpgaPersonality.QUANTUM:
                _, op, load = xfer_on(ser, 8, p.HostOpcode.DEV_LOAD_FPGA, bytes([p.FpgaPersonality.QUANTUM]))
                if load[:2] != bytes([0, p.FpgaPersonality.QUANTUM]):
                    raise RuntimeError("Unable to load quantum bitstream")
            print(f"[1/6] HELLO: proto=v{ver}, fpga=0x{pers:02X}, free_sram={free_sram} B")

            _, op, rsp = xfer_on(ser, 2, p.HostOpcode.Q_RUN_CIRCUIT, bytes([p.QuantumBackend.FPGA_RESIDENT, 2, 2]) + build_bell_uops())
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"FPGA Bell failed code={rsp[0]}")
            check_ghz(rsp, 2)
            print("[2/6] FPGA Bell (|00>+|11>):")
            print_state(rsp[2:])

            _, op, rsp = xfer_on(ser, 3, p.HostOpcode.Q_RUN_CIRCUIT, bytes([p.QuantumBackend.FPGA_RESIDENT, 3, 3]) + build_ghz3_uops())
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"FPGA GHZ-3 failed code={rsp[0]}")
            check_ghz(rsp, 3)
            print("[3/6] FPGA 3-qubit GHZ (|000>+|111>):")
            print_state(rsp[2:])

            _, op, rsp = xfer_on(ser, 4, p.HostOpcode.DEV_LOAD_FPGA, bytes([p.FpgaPersonality.MLKEM]))
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"Load ML-KEM failed code={rsp[0]}")
            _, loaded_pers, load_ms = struct.unpack("<BBI", rsp)
            print(f"[4/6] Hot-swap -> ML-KEM: pers=0x{loaded_pers:02X} in {load_ms} ms")

            _, op, rsp = xfer_on(ser, 5, p.HostOpcode.PQC_MLKEM_DEMO)
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"ML-KEM demo failed code={rsp[0]}")
            _, mism, us = struct.unpack("<BHI", rsp)
            print(f"[5/6] FPGA ML-KEM NTT->INTT 256-coeff roundtrip: mismatches={mism}/256, elapsed={us} us")
            if mism != 0:
                return 1

            _, op, rsp = xfer_on(ser, 6, p.HostOpcode.DEV_LOAD_FPGA, bytes([p.FpgaPersonality.QUANTUM]))
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"Reload Quantum failed code={rsp[0]}")
            _, loaded_pers, load_ms = struct.unpack("<BBI", rsp)
            _, op, rsp = xfer_on(ser, 7, p.HostOpcode.Q_RUN_CIRCUIT, bytes([p.QuantumBackend.FPGA_RESIDENT, 2, 2]) + build_bell_uops())
            if op == p.HostOpcode.ERR_RSP:
                raise RuntimeError(f"Post-reload FPGA Bell failed code={rsp[0]}")
            check_ghz(rsp, 2)
            print(f"[6/6] Hot-swap -> Quantum (0x{loaded_pers:02X}, {load_ms} ms) + Bell re-verify OK")
            print_state(rsp[2:])
        finally:
            ser.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
