import io
import json
import struct
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import shrike_port
import studio_server as studio
from sqc_proto import HostOpcode as Op


class Connections(unittest.TestCase):
    def test_requires_known_uart_even_for_explicit_port(self):
        uart = SimpleNamespace(vid=0x1a86, pid=0x55d4, device="uart")
        other = SimpleNamespace(vid=0x1a86, pid=0x55d4, device="second")
        debug = SimpleNamespace(vid=0x303a, pid=0x1001, device="debug")
        with patch.object(shrike_port, "comports", return_value=[uart, debug]):
            self.assertEqual(shrike_port.choose_port(), "uart")
            with self.assertRaises(ValueError):
                shrike_port.choose_port("debug")
        with patch.object(shrike_port, "comports", return_value=[uart, other]):
            with self.assertRaises(ValueError):
                shrike_port.choose_port()
            self.assertEqual(shrike_port.choose_port("second"), "second")

    def test_wrong_fpga_closes_port(self):
        session = studio.ShrikeSession(None)
        port = session._ser = Mock()
        replies = [(Op.DEV_HELLO, struct.pack("<BBBI", 1, 81, 0, 240000), {}),
                   (Op.Q_RUN_V2, bytes(18), {})]
        with patch.object(session, "xfer", side_effect=replies):
            with self.assertRaisesRegex(RuntimeError, "FPGA self-test"):
                session.identify()
        port.close.assert_called_once()
        self.assertFalse(session._verified)

    def test_rejects_invalid_hello_before_sending_jobs(self):
        for version, pers, status, heap in [(0, 81, 0, 1), (1, 0, 0, 100), (1, 81, 1, 100), (1, 81, 0, 0)]:
            session = studio.ShrikeSession(None)
            reply = struct.pack("<BBBI", version, pers, status, heap)
            with patch.object(session, "xfer", return_value=(Op.DEV_HELLO, reply, {})) as send:
                with self.assertRaises(RuntimeError):
                    session.identify()
                send.assert_called_once_with(Op.DEV_HELLO)

    def test_no_disconnected_api_jobs(self):
        with patch.object(studio, "SESSION", studio.ShrikeSession(None), create=True), \
                patch.object(shrike_port, "comports", return_value=[]):
            for route in ("quantum/run", "quantum/verify", "protocols/run", "quantum/qiskit", "mlkem/run"):
                request = Mock(path="/api/" + route, headers={}, rfile=io.BytesIO())
                studio.StudioHandler.do_POST(request)
                request._dispatch.assert_not_called()
                status, body = request._send_json.call_args.args
                self.assertEqual(status, 503)
                self.assertFalse(body["connected"])

    def test_no_software_engines(self):
        for name in ("browser", "host"):
            body = json.dumps({"backend": name}).encode()
            request = Mock(path="/api/quantum/run", headers={"Content-Length": len(body)}, rfile=io.BytesIO(body))
            studio.StudioHandler.do_POST(request)
            request._dispatch.assert_not_called()
            self.assertEqual(request._send_json.call_args.args[0], 400)
