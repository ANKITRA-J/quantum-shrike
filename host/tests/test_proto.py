import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import sqc_cli
import sqc_proto as p


class TestSqcProto(unittest.TestCase):
    def test_cobs_roundtrip_with_zeros_and_long_runs(self):
        for sample in [b"", b"\x00", b"\x00\x00\x01\x00", bytes(range(256)) * 2]:
            enc = p.cobs_encode(sample)
            self.assertNotIn(0, enc)
            self.assertEqual(p.cobs_decode(enc), sample)

    def test_packet_encode_decode(self):
        uops = sqc_cli.build_bell_uops()
        payload = bytes([p.QuantumBackend.FPGA_RESIDENT, 2, 2]) + uops
        pkt = p.encode_packet(7, p.HostOpcode.Q_RUN_CIRCUIT, payload)
        self.assertTrue(pkt.endswith(b"\x00"))
        seq, op, dec_payload = p.decode_packet(pkt)
        self.assertEqual(seq, 7)
        self.assertEqual(op, p.HostOpcode.Q_RUN_CIRCUIT)
        self.assertEqual(dec_payload, payload)

    def test_crc_tamper_rejected(self):
        pkt = bytearray(p.encode_packet(1, p.HostOpcode.DEV_HELLO, b"\x00\x01"))
        pkt[4] ^= 0x01
        with self.assertRaises(ValueError):
            p.decode_packet(bytes(pkt))


if __name__ == "__main__":
    unittest.main()
