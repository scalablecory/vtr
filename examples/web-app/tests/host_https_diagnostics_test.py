"""Forced failures for the ordinary host HTTPS harness diagnostics; no network needed."""
import contextlib
import io
import os
import ssl
import subprocess
import sys
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', 'hello-web', 'tests'))
import m1_test as m1  # noqa: E402
import hello_linux_test as hello  # noqa: E402


class Diagnostics(unittest.TestCase):
    def test_tls_failure_retains_phase(self):
        context = mock.Mock()
        context.wrap_socket.side_effect = ssl.SSLEOFError('forced transport EOF')
        with mock.patch.object(hello.socket, 'create_connection'):
            status, error, field = hello.get(8443, '/items/1', tls=context)
        self.assertIsNone(status)
        self.assertIsNone(field)
        self.assertTrue(error.startswith('TLS handshake: '), error)
        self.assertIn('forced transport EOF', error)

    def test_failed_server_output_is_retained_and_bounded(self):
        proc = types.SimpleNamespace(stdout=io.StringIO('old-stdout' + 'o' * 2000),
                                     stderr=io.StringIO('old-stderr' + 'e' * 3990 + 'alert 50!!'))
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            hello.print_failure_output(proc, True)
        text = output.getvalue()
        self.assertTrue(text.startswith('o' * 2000))
        self.assertTrue(text.endswith('alert 50!!'))
        self.assertNotIn('old-stdout', text)
        self.assertNotIn('old-stderr', text)
        self.assertLessEqual(len(text), 6050)

    def run_clients(self, mode):
        actual_popen = subprocess.Popen
        commands, children = [], []
        # Real child processes write beyond pipe capacity to stderr: file-backed
        # capture must not deadlock, and diagnostic text must not satisfy stdout.
        child = ('import sys; i=int(sys.argv[1]); mode=sys.argv[2]; '
                 'sys.stderr.write("OLD-DIAGNOSTIC" + "x"*100000 + '
                 '"\\nHello from vtr!\\nTLS-FLIGHT-TAIL\\n"); '
                 'print("bad response" if mode=="stdout" and i==11 else "Hello from vtr!"); '
                 'sys.exit(35 if mode=="failure" and i==11 else 0)')

        def launch(command, **kwargs):
            index = len(commands)
            commands.append(command)
            proc = actual_popen([sys.executable, '-c', child, str(index), mode], **kwargs)
            children.append(proc)
            return proc

        try:
            with mock.patch.object(m1.subprocess, 'Popen', launch):
                m1.check_https_clients('127.0.0.1', 'test-ca.pem')
        finally:
            self.assertEqual(len(commands), 16)
            self.assertTrue(all(p.returncode is not None for p in children))
            for command in commands[:8]:
                self.assertIn('http://127.0.0.1/', command)
            for command in commands[8:]:
                self.assertIn('--verbose', command)
                self.assertIn('--tlsv1.3', command)
                self.assertIn('--cacert', command)
                self.assertIn('test-ca.pem', command)
                self.assertIn('--resolve', command)
                self.assertIn('https://vtr.local/', command)

    def test_curl_failure_retains_bounded_failed_client_transcript(self):
        with self.assertRaises(RuntimeError) as caught:
            self.run_clients('failure')
        text = str(caught.exception)
        self.assertIn('HTTPS curl 11 failed', text)
        self.assertIn('TLS-FLIGHT-TAIL', text)
        self.assertNotIn('OLD-DIAGNOSTIC', text)
        self.assertLess(len(text), 4300)

    def test_diagnostic_greeting_does_not_satisfy_response_assertion(self):
        with self.assertRaisesRegex(RuntimeError, 'HTTPS curl 11 failed'):
            self.run_clients('stdout')

    def test_success_with_large_stderr_keeps_response_contract(self):
        self.run_clients('success')


if __name__ == '__main__':
    unittest.main()
