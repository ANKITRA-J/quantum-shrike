import importlib.util
import struct
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import sqc_proto as p
import studio_server as studio
import sqc_cli

H9 = [dict(op=4, target=q) for q in range(9)]


class MockBoard:
    """Packet-level board for independent full-vector and framing regression tests."""
    def __init__(self, change=None):
        self.change = change

    def ensure_personality(self, pers):
        return []

    def port_name(self):
        return "test"

    def xfer(self, op, payload=b""):
        if op == p.HostOpcode.Q_RUN_V2:
            self.backend, self.n, _ = payload[:3]
            self.vec = [724] * (1 << self.n)
            if self.backend != 2 and self.change:
                self.change(self.vec)
            data = bytes([0, self.backend])
            if self.n <= 9:
                data += self.read(0, 1 << self.n)
        elif op == p.HostOpcode.Q_READ_RESULTS:
            data = bytes([0, self.backend]) + payload + self.read(*struct.unpack("<HH", payload))
        elif op == p.HostOpcode.Q_GET_METRICS:
            data = struct.pack("<BBBBIIIII", 0, self.backend, self.n, 0, 125, 6, 45, 52, 3)
        else:
            raise AssertionError(op)
        return op, data, {}

    def read(self, offset, count):
        return b"".join(struct.pack("<hh", 0, v) for v in self.vec[offset:offset+count])

    read_chunked_state = studio.ShrikeSession.read_chunked_state


class TestStudio(unittest.TestCase):
    def test_hidden_sign_change(self):
        with patch.object(studio, 'SESSION', MockBoard(lambda v: v.__setitem__(511, -724)), create=True):
            result = studio.verify_quantum(9, H9)
        self.assertFalse(result["bit_exact_fpga_vs_esp32"])
        self.assertEqual((result["checked"], result["mismatches"], result["first_difference"]["idx"]),
                         (512, 1, 511))

    def test_indices_and_tiled_width(self):
        with patch.object(studio, 'SESSION', MockBoard(lambda v: v.__setitem__(1023, 0)), create=True):
            result = studio.verify_quantum(10, H9)
        self.assertEqual((result["checked"], result["first_difference"]["idx"]), (1024, 1023))
        with patch.object(studio, 'SESSION', MockBoard(), create=True):
            self.assertEqual(studio.verify_quantum(12, H9)["checked"], 4096)

    def test_bad_chunk(self):
        session = studio.ShrikeSession(None)
        with patch.object(session, 'xfer', return_value=(p.HostOpcode.Q_READ_RESULTS,
                struct.pack("<BBHH", 0, 1, 512, 512) + bytes(2048), {})):
            with self.assertRaises(RuntimeError):
                session.read_chunked_state(10, 1)

    def test_wrong_sequence_and_op(self):
        seq, op = 7, p.HostOpcode.DEV_HELLO

        class Serial:
            def __init__(self):
                self.frames = iter(p.encode_packet(i, k, b"reply") for i, k in
                                   [(6, op), (7, 32), (7, op)])

            def read_until(self, delim):
                return next(self.frames)

            def write(self, _):
                pass

        self.assertEqual(studio.ShrikeSession(None)._raw_xfer(Serial(), seq, op, b"")[:2], (seq, op))
        self.assertEqual(sqc_cli.xfer_on(Serial(), seq, op)[:2], (seq, op))

    def test_other_shots_and_noise(self):
        result = studio._exec_quantum_on_backend("host", 9, H9, 1024, 42)
        self.assertEqual(result["other_shots"], 904)
        self.assertEqual(result["active_states"], 512)
        self.assertAlmostEqual(result["other_prob"], 0.875)
        self.assertEqual(sum(x["shots"] for x in result["states"]) + result["other_shots"], 1024)
        self.assertEqual(studio.readout_distribution([1, 0, 0, 0], 2, 0.5), [0.25]*4)

    def test_packing_and_validation(self):
        for q in range(9, 15):
            with self.assertRaises(ValueError):
                p.pack_uop24(1, 0, 0, 1 << q)
            self.assertEqual(p.pack_uop32(1, 0, 0, 1 << q)[3], 1 << (q-9))
        p.validate_circuit(12, [dict(op=9, target=11, swap=1, ctrl=1024)]*64)
        for ops in [[dict(op=1, target=12)], [dict(op=9, target=1, swap=1)],
                    [dict(op=1, target=1, ctrl=2)], [dict(op=1)]*65]:
            with self.assertRaises(ValueError):
                p.validate_circuit(12, ops)

    def test_x25519_rfc7748(self):
        a = bytes.fromhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a")
        b = bytes.fromhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")
        self.assertEqual(studio.x25519_scalarmult(a, b).hex(),
                         "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742")

    @unittest.skipUnless(importlib.util.find_spec("qiskit"), "Optional Qiskit integration")
    def test_qiskit(self):
        from qiskit_bridge import compare_isolated
        ops = H9 + [dict(op=i, target=1, ctrl=5, swap=8 if i == 9 else 0) for i in range(1,10)]
        result = compare_isolated(9, ops)
        self.assertEqual(result["checked"], 512)
        self.assertLess(result["max_error"], 1e-9)
        self.assertTrue(result["match"])
