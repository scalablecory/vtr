"""Deterministic startup, ownership, readiness and teardown tests."""
import importlib.util
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location(
    'pipeline_under_test', HERE / 'pipeline_interop_test.py')
PIPELINE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PIPELINE)


class NginxPeerTest(unittest.TestCase):
    def setUp(self):
        self.processes = []
        real_popen = subprocess.Popen

        def spawn(*args, **kwargs):
            process = real_popen(*args, **kwargs)
            self.processes.append(process)
            return process

        patch = mock.patch.object(PIPELINE.subprocess, 'Popen', side_effect=spawn)
        patch.start()
        self.addCleanup(patch.stop)
        self.addCleanup(self.cleanup_processes)

    def cleanup_processes(self):
        for process in self.processes:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=0.3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=1)

    def peer(self, root, mode='ready', timeout=2):
        return PIPELINE.nginx_peer(
            [sys.executable, str(HERE / 'nginx_peer_fixture.py'), mode, root], root, timeout)

    def reaped(self):
        self.assertTrue(self.processes)
        for process in self.processes:
            self.assertIsNotNone(process.returncode, 'owned fixture was not reaped')
            self.assertEqual(process.wait(timeout=0.1), process.returncode)

    def response(self, port):
        deadline = time.monotonic() + 1
        with socket.create_connection(('127.0.0.1', port), timeout=1) as client:
            client.sendall(b'GET /0 HTTP/1.0\r\n\r\n')
            response = b''
            while True:
                remaining = deadline - time.monotonic()
                self.assertGreater(remaining, 0)
                client.settimeout(remaining)
                chunk = client.recv(4096)
                if not chunk:
                    break
                response += chunk
                self.assertLessEqual(len(response), 8192)
            self.assertEqual(response,
                             b'HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\nfile 0\n')

    def test_delayed_readiness_and_usable_client_connection(self):
        with tempfile.TemporaryDirectory() as root:
            start = time.monotonic()
            with self.peer(root, 'delay') as port:
                self.assertGreater(time.monotonic() - start, 0.6)
                self.response(port)
            self.reaped()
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
            self.reaped()

    def test_never_ready_is_bounded_and_reaped(self):
        with tempfile.TemporaryDirectory() as root:
            start = time.monotonic()
            with self.assertRaisesRegex(RuntimeError, 'readiness deadline'):
                with self.peer(root, 'never', timeout=0.2):
                    self.fail('listening alone is not readiness')
            self.assertLess(time.monotonic() - start, 1)
            self.reaped()

    def test_termination_escalates_and_reaps(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(RuntimeError, 'readiness deadline') as error:
                with self.peer(root, 'stubborn', timeout=0.5):
                    self.fail('stubborn peer is not ready')
            self.assertIn('fixture ignores SIGTERM', str(error.exception))
            self.reaped()
            self.assertEqual(self.processes[-1].returncode, -signal.SIGKILL)

    def test_fragmented_readiness_and_client_response(self):
        with tempfile.TemporaryDirectory() as root:
            with self.peer(root, 'fragmented') as port:
                self.response(port)
            self.reaped()

    def test_client_failure_cleans_up(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(RuntimeError, 'client failed'):
                with self.peer(root):
                    raise ValueError('client failed')
            self.reaped()

    def test_concurrent_owned_ports(self):
        with tempfile.TemporaryDirectory() as first, tempfile.TemporaryDirectory() as second:
            with self.peer(first) as a, self.peer(second) as b:
                self.assertNotEqual(a, b)
            self.reaped()


if __name__ == '__main__':
    unittest.main()
