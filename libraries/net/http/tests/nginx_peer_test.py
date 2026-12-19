"""Deterministic startup, ownership, readiness and teardown tests."""
import importlib.util
import os
from pathlib import Path
import socket
import sys
import tempfile
import time
import unittest

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location(
    'pipeline_under_test', HERE / 'pipeline_interop_test.py')
PIPELINE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PIPELINE)


class NginxPeerTest(unittest.TestCase):
    def peer(self, root, mode='ready', timeout=2):
        return PIPELINE.nginx_peer(
            [sys.executable, str(HERE / 'nginx_peer_fixture.py'), mode, root], root, timeout)

    def reaped(self, root):
        pid = int(Path(root, 'fixture.pid').read_text())
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)

    def test_delayed_readiness_and_usable_client_connection(self):
        with tempfile.TemporaryDirectory() as root:
            start = time.monotonic()
            with self.peer(root, 'delay') as port:
                self.assertGreater(time.monotonic() - start, 0.6)
                with socket.create_connection(('127.0.0.1', port), timeout=1) as client:
                    client.sendall(b'GET /0 HTTP/1.0\r\n\r\n')
                    self.assertTrue(client.recv(4096).endswith(b'file 0\n'))
            self.reaped(root)
            with self.assertRaises(ConnectionRefusedError):
                socket.create_connection(('127.0.0.1', port), timeout=1)

    def test_startup_failure_immediate_and_complete_diagnostics(self):
        with tempfile.TemporaryDirectory() as root:
            start = time.monotonic()
            with self.assertRaisesRegex(RuntimeError, 'exited 1.*\nnginx diagnostics:') as error:
                with self.peer(root, 'fail'):
                    self.fail('failure fixture required')
            self.assertIn('fixture startup diagnostic', str(error.exception))
            self.assertLess(time.monotonic() - start, 1)
            self.reaped(root)

    def test_never_ready_is_bounded_and_reaped(self):
        with tempfile.TemporaryDirectory() as root:
            start = time.monotonic()
            with self.assertRaisesRegex(RuntimeError, 'readiness deadline'):
                with self.peer(root, 'never', timeout=0.2):
                    self.fail('listening alone is not readiness')
            self.assertLess(time.monotonic() - start, 1)
            self.reaped(root)

    def test_termination_escalates_and_reaps(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(RuntimeError, 'readiness deadline'):
                with self.peer(root, 'stubborn', timeout=0.2):
                    self.fail('stubborn peer is not ready')
            self.reaped(root)

    def test_client_failure_cleans_up(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(RuntimeError, 'client failed'):
                with self.peer(root):
                    raise ValueError('client failed')
            self.reaped(root)

    def test_concurrent_owned_ports(self):
        with tempfile.TemporaryDirectory() as first, tempfile.TemporaryDirectory() as second:
            with self.peer(first) as a, self.peer(second) as b:
                self.assertNotEqual(a, b)
            self.reaped(first)
            self.reaped(second)


if __name__ == '__main__':
    unittest.main()
