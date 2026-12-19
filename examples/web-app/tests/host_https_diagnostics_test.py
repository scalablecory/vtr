"""Forced failures for the ordinary host HTTPS harness diagnostics; no network needed."""
import contextlib
import io
import os
import ssl
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', 'hello-web', 'tests'))
import m1_test as m1  # noqa: E402
import hello_linux_test as hello  # noqa: E402
import mdns_rival  # noqa: E402


class Diagnostics(unittest.TestCase):
    def test_tls_failure_retains_phase(self):
        context = mock.Mock()
        context.wrap_socket.side_effect = ssl.SSLEOFError('forced transport EOF')
        raw = mock.Mock()
        raw.getsockname.return_value = ('127.0.0.1', 33333)
        raw.getpeername.return_value = ('127.0.0.1', 8443)
        with mock.patch.object(hello.socket, 'create_connection', return_value=raw):
            status, error, field = hello.get(8443, '/items/1', tls=context)
        self.assertIsNone(status)
        self.assertIsNone(field)
        self.assertTrue(error.startswith('TLS handshake: '), error)
        self.assertIn('forced transport EOF', error)
        self.assertIn('TCP local=[127.0.0.1]:33333 remote=[127.0.0.1]:8443', error)

    def test_mdns_connect_failure_retains_original_exception_and_unknown_tuple(self):
        context = mock.Mock()
        with mock.patch.object(mdns_rival.socket, 'create_connection',
                               side_effect=ConnectionRefusedError('original connect failure')):
            with self.assertRaises(ConnectionRefusedError) as raised:
                mdns_rival.get_cert('127.0.0.1', 8443, context, 'vtr-2.local')
            self.assertEqual(raised.exception.vtr_tcp, 'TCP tuple unavailable')
            with contextlib.ExitStack() as patches:
                patches.enter_context(mock.patch.object(m1.netns, 'mdns_query',
                                                        return_value='127.0.0.1'))
                patches.enter_context(mock.patch.object(mdns_rival.self_signed_check, 'identity',
                                                        return_value=('fingerprint', 'pin')))
                patches.enter_context(mock.patch.object(mdns_rival.self_signed_check, 'trust',
                                                        return_value=('fixture.pem', context)))
                patches.enter_context(mock.patch.object(mdns_rival, 'dns_names',
                                                        return_value=['vtr-2.local']))
                problem = mdns_rival.check_renamed('vtr', '127.0.0.1', 8443, lambda: '',
                                                  'fixture', None, '::1', lambda text: None)
            self.assertIn('original connect failure', problem)
            self.assertIn('TCP tuple unavailable', problem)

    def test_failed_collector_does_not_mask_actual_m1_driver_failure(self):
        app = mock.Mock()
        app.poll.return_value = None
        app.wait.return_value = 0

        def launch(command, **kwargs):
            if command[0] == 'tcpdump':
                raise OSError('collector unavailable')
            return app

        output = io.StringIO()
        with contextlib.ExitStack() as patches:
            credentials = patches.enter_context(tempfile.TemporaryDirectory())
            actual_mkdtemp = tempfile.mkdtemp

            def owned_directory(*args, **kwargs):
                if kwargs.get('prefix') == 'vtr-m1-tls-':
                    return credentials
                return actual_mkdtemp(*args, **kwargs)

            for owner, name, value in [
                    (sys, 'argv', ['m1_test.py', 'linux-sockets', 'fixture', '--https']),
                    (m1.netns, 'reexec_in_netns', mock.Mock()),
                    (m1.netns, 'setup_dummy', mock.Mock()),
                    (m1.netns, 'resolve', mock.Mock(return_value='127.0.0.9')),
                    (m1, 'make_credentials', mock.Mock(return_value=('ca', 'chain', 'key'))),
                    (m1.qemu_run, 'output_file', mock.Mock(return_value=io.StringIO('SERVER LOG'))),
                    (m1.subprocess, 'Popen', launch)]:
                patches.enter_context(mock.patch.object(owner, name, value))
            patches.enter_context(mock.patch.object(m1.tempfile, 'mkdtemp', owned_directory))
            patches.enter_context(contextlib.redirect_stderr(output))
            with self.assertRaises(SystemExit) as raised:
                m1.main()
        self.assertIn('resolved to 127.0.0.9, expected 192.168.100.1', str(raised.exception))
        self.assertIn('collector unavailable', output.getvalue())
        self.assertIn('SERVER LOG', output.getvalue())
        app.terminate.assert_called()
        app.wait.assert_called()
        self.assertFalse(os.path.exists(credentials))

    def test_primary_flow_control_survives_noise_through_actual_m1_failure_carrier(self):
        actual_popen = subprocess.Popen
        primary = ('original TLS failure TCP local=[127.0.0.1]:33333 '
                   'remote=[127.0.0.1]:443')
        first = ('1.0 lo In IP 127.0.0.1.33333 > 127.0.0.1.443: '
                 'Flags [R.], seq 881, ack 2, length 0')
        noise = ('2.0 lo In IP 127.0.0.1.44444 > 127.0.0.1.443: '
                 'Flags [R.], seq 999, ack 2, length 0\n')

        def launch(command, **kwargs):
            script = ('import sys; print("listening on any, link-type LINUX_SLL2 '
                      '(Linux cooked v2), snapshot length 60 bytes",file=sys.stderr); '
                      'print(%r); print(%r*3000); print("3001 packets captured\\n'
                      '0 packets dropped by kernel",file=sys.stderr)' % (first, noise))
            child = actual_popen([sys.executable, '-c', script], **kwargs)
            child.wait(timeout=3)
            return child

        with mock.patch.object(m1.tcp_control.subprocess, 'Popen', launch):
            capture = m1.tcp_control.Capture(443, families=(4,))
        evidence = capture.evidence(primary)
        output = io.StringIO()
        with contextlib.redirect_stderr(output), self.assertRaises(SystemExit) as raised:
            m1.fail(primary, [('TCP controls before application cleanup', evidence)])
        self.assertIn('original TLS failure', str(raised.exception))
        self.assertIn('--- primary control ---\n' + first, output.getvalue())
        self.assertIn('primary_packets=1', output.getvalue())
        self.assertIn('kernel_drops=0', output.getvalue())
        self.assertIn('OUTPUT TRUNCATED', output.getvalue())
        self.assertLess(len(output.getvalue()), 67000)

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
                template = command[command.index('--write-out') + 1]
                self.assertIn('%{stderr}', template)
                self.assertIn('local=[%{local_ip}]:%{local_port}', template)
                self.assertIn('remote=[%{remote_ip}]:%{remote_port}', template)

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
