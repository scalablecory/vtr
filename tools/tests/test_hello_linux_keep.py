"""examples/hello-web/tests/hello_linux_test.py's --keep and its wait for the serving lines, over
a stand-in for the host (no built program, no namespace). Mutations:
tools/tests/hello_linux_keep_mutations.json."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import textwrap
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'examples' / 'hello-web' / 'tests'
sys.path.insert(0, str(TESTS))
import hello_linux_test as hello  # noqa: E402

PRINT = ':'.join(['AB'] * 32)
PIN = 'A' * 43 + '='
PLAIN = ['serving on http://127.0.0.1:8080/']
SECURE = ['certificate: self-signed, sha256 fingerprint ' + PRINT,
          'certificate: key pin sha256//' + PIN, 'serving on https://127.0.0.1:8443/']
H3 = ['serving on h3://127.0.0.1:8443/']
# The process that calls keep(), as the namespace's script does.
CALLER = '''
import sys
sys.path.insert(0, {tests!r})
import hello_linux_test as hello
hello.h3_fetch.python = lambda: '/aioquic/python'
problem = hello.keep([sys.executable, {host!r}], {secure}, {h3}, {ipv6})
print('kept: %s' % problem, flush=True)
'''


# What the stand-in does until its SIGTERM, which is blocked from its start, so one that comes
# early waits for this. A handler and signal.pause() lose one that comes between the
# interpreter's last look for signals and the system call: 13 of 9,842 on a busy processor.
UNTIL_TERM = 'signal.sigwait([signal.SIGTERM])'


class KeepTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.host = os.path.join(tmp.name, 'host.py')

    def start(self, lines, *, then=UNTIL_TERM, secure=False, h3=False, ipv6=False):
        """keep() in a process of its own over a host that prints LINES and runs THEN."""
        Path(self.host).write_text(textwrap.dedent('''
            import os, signal, sys
            signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGTERM])
            for line in %r:
                print(line, flush=True)
            %s
            ''') % (lines, then))
        caller = subprocess.Popen(
            [sys.executable, '-c', CALLER.format(tests=str(TESTS), host=self.host,
                                                 secure=secure, h3=h3, ipv6=ipv6)],
            stdout=subprocess.PIPE, text=True, start_new_session=True)
        self.addCleanup(caller.stdout.close)
        self.addCleanup(caller.wait)

        def end():
            """The caller and a host it left behind."""
            try:
                os.killpg(caller.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass

        self.addCleanup(end)
        limit = threading.Timer(30, end)  # a run that hangs ends as a failure
        limit.start()
        self.addCleanup(limit.cancel)
        return caller

    def kept(self, caller, last):
        """What it prints up to the line that has LAST."""
        shown = ''
        for line in caller.stdout:
            shown += line
            if last in line:
                return shown
        self.fail('no %r in %r' % (last, shown))

    def test_the_host_stays_up_until_a_signal_and_then_stops_cleanly(self):
        for name in ('SIGTERM', 'SIGINT'):
            with self.subTest(signal=name):
                caller = self.start(PLAIN)
                shown = self.kept(caller, '/now')
                enter = 'nsenter -t %d -U -n -m --preserve-credentials' % caller.pid
                self.assertIn(enter + ' curl -si http://127.0.0.1:8080/now\n', shown)
                self.assertNotIn('8443', shown)
                self.assertIsNone(caller.poll())
                caller.send_signal(getattr(signal, name))
                self.assertEqual(caller.stdout.read(), 'kept: None\n')

    def test_the_commands_for_https_and_http3_name_the_hosts_pin(self):
        caller = self.start(PLAIN + SECURE + H3, secure=True, h3=True)
        shown = self.kept(caller, 'h3_client.py')
        self.assertIn('--pinnedpubkey "sha256//%s" https://127.0.0.1:8443/\n' % PIN, shown)
        self.assertIn('/aioquic/python %s 127.0.0.1 8443 --pin %s /\n'
                      % (TESTS / 'h3_client.py', PIN), shown)

    def test_a_host_that_ends_ends_the_wait_and_is_a_failure(self):
        caller = self.start(PLAIN + ['a later line'], then='sys.exit(3)')
        self.assertIn('a later line\nkept: the host ended with status 3\n', caller.stdout.read())

    def test_a_host_that_does_not_serve_all_it_should_is_stopped(self):
        # Its output ends, but the process does not: left behind, it would hold this pipe.
        caller = self.start(PLAIN, then='os.close(1); ' + UNTIL_TERM, secure=True)
        self.assertIn('kept: output ', caller.stdout.read())
        caller.wait()
        with self.assertRaises(ProcessLookupError):  # nobody is left in its group
            os.killpg(caller.pid, 0)


class ServingLinesTest(unittest.TestCase):
    def test_every_listener_asked_for_is_waited_for(self):
        lines = PLAIN + ['serving on http://[::1]:8080/'] + SECURE + [
            'serving on https://[::1]:8443/'] + H3 + ['serving on h3://[::1]:8443/']
        for absent in [None] + lines:
            with self.subTest(absent=absent), tempfile.TemporaryFile(mode='w+') as out:
                out.write(''.join(line + '\n' for line in lines if line != absent))
                out.seek(0)
                host = type('Host', (), {'stdout': out})
                if absent is None:
                    self.assertEqual(hello.wait_serving(host, True, True, True),
                                     '\n'.join(lines))
                else:
                    with self.assertRaises(RuntimeError):
                        hello.wait_serving(host, True, True, True)


if __name__ == '__main__':
    unittest.main()
