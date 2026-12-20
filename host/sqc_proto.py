"""COBS + CRC-16/CCITT binary protocol codec matching common/sqc_protocol.h."""
import struct
from enum import IntEnum

HOST_FRAME_MAGIC = 0x5351
HOST_PROTO_VERSION = 0x01


class FpgaPersonality(IntEnum):
    NONE = 0x00
    QUANTUM = 0x51
    MLKEM = 0x50
    MLDSA = 0x44


class QuantumBackend(IntEnum):
    FPGA_RESIDENT = 0
    FPGA_TILED = 1
    ESP32_SW = 2


class QMicroOp(IntEnum):
    NOP = 0x0
    X = 0x1
    Y = 0x2
    Z = 0x3
    H = 0x4
    S = 0x5
    SDG = 0x6
    T = 0x7
    TDG = 0x8
    SWAP = 0x9
    INIT_ZERO = 0xA


class HostOpcode(IntEnum):
    DEV_HELLO = 0x10
    DEV_LOAD_FPGA = 0x11
    Q_RUN_CIRCUIT = 0x20
    Q_READ_RESULTS = 0x21
    Q_GET_METRICS = 0x22
    Q_RUN_V2 = 0x23
    PQC_MLKEM_NTT = 0x30
    PQC_MLKEM_INTT = 0x31
    PQC_MLKEM_DEMO = 0x32
    PQC_MLKEM_KEM = 0x33
    PQC_SLHDSA_DEMO = 0x34
    ERR_RSP = 0xFF


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else ((crc << 1) & 0xFFFF)
    return crc


def cobs_encode(data: bytes) -> bytes:
    out = bytearray([0])
    code_idx = 0
    code = 1
    for b in data:
        if b == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                code_idx = len(out)
                out.append(0)
                code = 1
    out[code_idx] = code
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        code = data[i]
        i += 1
        if code == 0 or i + code - 1 > n:
            raise ValueError("invalid COBS frame")
        out.extend(data[i : i + code - 1])
        i += code - 1
        if code < 0xFF and i < n:
            out.append(0)
    return bytes(out)


def pack_uop24(op: int, target_q: int, swap_q2: int = 0, ctrl_mask: int = 0, flags: int = 0) -> bytes:
    if not 0 <= ctrl_mask <= 0x1FF:
        raise ValueError("Legacy micro-ops only support controls on q0..q8")
    if any(not 0 <= x <= 15 for x in (op, target_q, swap_q2)) or not 0 <= flags <= 7:
        raise ValueError("Invalid micro-op field")
    word = (
        ((op & 0xF) << 20)
        | ((target_q & 0xF) << 16)
        | ((swap_q2 & 0xF) << 12)
        | ((ctrl_mask & 0x1FF) << 3)
        | (flags & 0x7)
    )
    return word.to_bytes(3, "little")


def pack_uop32(op: int, target_q: int, swap_q2: int = 0, ctrl_mask: int = 0) -> bytes:
    """Q_RUN_V2 appends control bits 9..14 to the legacy 24-bit word."""
    if not 0 <= ctrl_mask < (1 << 15):
        raise ValueError("Control mask exceeds 15 wires")
    return pack_uop24(op, target_q, swap_q2, ctrl_mask & 511) + bytes([ctrl_mask >> 9])


def validate_circuit(n, uops):
    if type(n) is not int or not 1 <= n <= 15:
        raise ValueError("Choose 1–15 qubits")
    if not isinstance(uops, list) or len(uops) > 64:
        raise ValueError("A circuit supports up to 64 operations")
    for i, g in enumerate(uops):
        if not isinstance(g, dict) or set(g) - {"op", "target", "swap", "ctrl"}:
            raise ValueError(f"Invalid operation {i + 1}")
        op, t, b, c = (g.get(k, 0) for k in ("op", "target", "swap", "ctrl"))
        if ("op" not in g or any(type(v) is not int for v in (op, t, b, c))
                or op not in range(11) or not 0 <= t < n or not 0 <= b < n
                or not 0 <= c < (1 << n) or c & (1 << t)
                or (op == QMicroOp.SWAP and (b == t or c & (1 << b)))
                or (op != QMicroOp.SWAP and b != 0)
                or (op in (QMicroOp.NOP, QMicroOp.INIT_ZERO) and c)):
            raise ValueError(f"Invalid gate, control or wire at operation {i + 1}")


def encode_packet(seq: int, op: int, payload: bytes = b"") -> bytes:
    hdr = struct.pack("<HBBBH", HOST_FRAME_MAGIC, HOST_PROTO_VERSION, seq & 0xFF, op & 0xFF, len(payload))
    body = hdr + payload
    crc = crc16_ccitt(body)
    raw = body + struct.pack("<H", crc)
    return cobs_encode(raw) + b"\x00"


def decode_packet(frame_with_zero: bytes) -> tuple[int, int, bytes]:
    raw_cobs = frame_with_zero[:-1] if frame_with_zero.endswith(b"\x00") else frame_with_zero
    pkt = cobs_decode(raw_cobs)
    if len(pkt) < 9:
        raise ValueError("short packet")
    magic, ver, seq, op, length = struct.unpack("<HBBBH", pkt[:7])
    if magic != HOST_FRAME_MAGIC or ver != HOST_PROTO_VERSION:
        raise ValueError("bad magic/version")
    if len(pkt) != 9 + length:
        raise ValueError("length mismatch")
    (rx_crc,) = struct.unpack("<H", pkt[7 + length : 9 + length])
    if rx_crc != crc16_ccitt(pkt[: 7 + length]):
        raise ValueError("CRC mismatch")
    return seq, op, pkt[7 : 7 + length]
