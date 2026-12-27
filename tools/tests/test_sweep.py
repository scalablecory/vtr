"""tools/netns/sweep.py and hold_links.py: two shell commands with times between their starts, and
a command beside the holders of the kernel's lock of links, in real namespaces. Mutations:
tools/tests/sweep_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

NETNS = Path(__file__).resolve().parents[1] / 'netns'


def load(name):
    s = importlib.util.spec_from_file_location('vtr_' + name, NETNS / (name + '.py'))
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


sweep, hold_links = load('sweep'), load('hold_links')
NAMESPACES = subprocess.run(['unshare', '-Urnmupf', '--mount-proc', 'ip', 'link', 'add', 'x',
                             'type', 'dummy'], capture_output=True).returncode == 0
A = 'touch /run/a; exec sleep 30'
B = 'test -e /run/a && echo clash; echo done; exec sleep 30'
SETUP = 'mount -t tmpfs none /run'


@unittest.skipUnless(NAMESPACES, 'needs unprivileged namespaces')
class Sweep(unittest.TestCase):
    def run_it(self, a, b, *args, later=('0', '0', '1')):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            status = sweep.main([a, b, '--setup', SETUP, '--bad', 'clash', '--count', '1',
                                 '--later', *later, *args])
        return status, out.getvalue()

    def test_the_times_that_fail_are_told_in_both_orders(self):
        status, out = self.run_it(A, B, '--good', '^done', '--seconds', '20', '--count', '2',
                                  later=('-0.5', '0.5', '0.5'))
        self.assertEqual(status, 1, out)
        self.assertIn('sweep: 6 trials, 3 times by 2, 4 at once: up to ', out)
        self.assertIn('\n    -0.5 s  0 of 2\n', out)
        self.assertIn('\n    +0.5 s  2 of 2  ##\n', out)
        self.assertRegex(out, r'sweep: \d of 6 trials failed, B from \+0(\.5)? to \+0\.5 s after ')

    def test_a_trial_without_an_answer_has_not_passed(self):
        for a, b, args, why in (
                ('exit 3', 'sleep 30', (), 'A ended with 3'),
                ('sleep 30', 'nosuchprogram', (), 'B ended with 127'),
                ('true', 'true', ('--good', 'done'), 'no line matched --good'),
                ('true', 'true', ('--setup', 'echo hm; false; true'), 'the setup failed (1): hm')):
            with self.subTest(why):
                status, out = self.run_it(a, b, '--seconds', '20', *args)
                self.assertEqual(status, 2, out)
                self.assertIn('s  0 of 1, 1 no answer\nsweep: no answer in 1: %s\n' % why, out)
                self.assertIn('0 of 1 trials failed, 1 gave no answer; ', out)
        status, out = self.run_it('true', 'true', '--seconds', '20')
        self.assertEqual((status, 'no answer' in out), (0, False), out)

    def test_a_trial_ends_with_its_time_and_leaves_nothing(self):
        # What A leaves behind in another session would be found by its argument.
        mark = '31.%d' % id(self)
        status, out = self.run_it('setsid sleep %s & sleep %s' % (mark, mark), 'sleep ' + mark,
                                  '--seconds', '0.3')
        self.assertEqual(status, 0, out)
        found = [p for p in Path('/proc').glob('[0-9]*/cmdline')
                 if mark.encode() in read(p) and b'sleep\0' in read(p)]
        self.assertEqual(found, [])

    def test_the_logs_say_who_printed_what_and_when(self):
        with tempfile.TemporaryDirectory() as d:
            self.run_it('echo one; exec sleep 30', 'echo clash', '--logs', d,
                        later=('0.2', '0.2', '1'))
            text = Path(d, 'B+0.2-1.log').read_text()
        self.assertRegex(text, r'^ +\d+ A one\n +\d+ B clash\nbad\n$')
        self.assertGreaterEqual(int(re.search(r'(\d+) B', text)[1]), 200)

    def test_a_trial_sees_only_its_own_network_and_name(self):
        host = Path('/proc/sys/kernel/hostname').read_text()
        with tempfile.TemporaryDirectory() as d:
            self.run_it('ip -o link | wc -l; hostname sweep-test; hostname', 'true', '--logs', d)
            self.assertRegex(Path(d, 'B+0-1.log').read_text(), r'A 1\n +\d+ A sweep-test\n')
        self.assertEqual(Path('/proc/sys/kernel/hostname').read_text(), host)


def read(path):
    try:
        return path.read_bytes()
    except OSError:
        return b''


class Arguments(unittest.TestCase):
    def test_the_times_have_both_ends(self):
        self.assertEqual(sweep.times(-0.2, 0.1, 0.1), [-0.2, -0.1, 0, 0.1])
        self.assertEqual(sweep.times(0, 1, 0.3), [0, 0.3, 0.6, 0.9])

    def test_what_makes_no_sense_is_a_usage_error(self):
        for args in (['--later', '0', '1', '0'], ['--later', '1', '0', '1'],
                     ['--later', '0', '1', '1', '--good', '('], ['--later', '0', '9', '0.001']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e, \
                    mock.patch.object(sweep, 'trial', side_effect=AssertionError):
                sweep.main(['a', 'b', '--bad', 'x', *args])
            self.assertEqual(e.exception.code, 2)


@unittest.skipUnless(NAMESPACES, 'needs unprivileged namespaces')
class HoldLinks(unittest.TestCase):
    """With few holders and for a moment: they slow the links of the whole computer."""

    def run_it(self, *words, measured=((0.1, 0.2), (9.0, 9.9))):
        code = ('import runpy, sys; sys.argv = sys.argv[1:]; '
                'm = runpy.run_path(sys.argv[0]); got = iter(%r); '
                'm["main"].__globals__["measured"] = lambda: next(got); sys.exit(m["main"]())'
                % (measured,))
        p = subprocess.run([sys.executable, '-c', code, str(NETNS / 'hold_links.py'),
                            '--holders', '2', '--links', '3', *words],
                           capture_output=True, text=True, timeout=60)
        return p.returncode, p.stdout, p.stderr

    def test_the_command_runs_beside_the_holders_and_gives_the_status(self):
        # The holders are the command's siblings: in another namespace, with the links that are up
        # and down in turn.
        status, out, err = self.run_it('--', 'sh', '-c', 'pgrep -P $PPID -af -- --hold; exit 5')
        self.assertEqual(status, 5, err)
        self.assertIn('--hold ', out)
        self.assertRegex(err, r'^hold_links: a change of a link elsewhere takes 9\.00 ms, one in '
                              r'ten over 9\.90 ms \(without the holders 0\.10 and 0\.20\)\n'
                              r'hold_links: 2 holders, each with the lock or in line for it for '
                              r'\d+% of \d+\.\d s, \d+\.\d ms at a time once it has it\n$')

    def test_they_have_the_lock_for_the_share(self):
        shares = []
        for share in ('0.9', '0.2'):
            err = self.run_it('--share', share, '--', 'sleep', '1')[2]
            shares.append(int(re.search(r'for (\d+)%', err)[1]))
        # A rest is a little longer than asked, which counts beside changes of a tenth of a ms.
        self.assertLess(shares[1], 25)
        self.assertGreater(shares[0], shares[1] + 15)

    def test_they_end_at_the_limit_and_when_the_tool_is_killed(self):
        status, _, err = self.run_it('--limit', '0.2', '--', 'sleep', '1')
        self.assertEqual(status, 0)
        self.assertIn('[note] the holders ended after their 0.2 s, before the command\n', err)
        out = self.run_it('--', 'sh', '-c', 'pgrep -P $PPID -f -- --hold; kill -9 $PPID')[1]
        self.assertTrue(out.split())
        # subprocess.run came back: the holders, who had its output open, have ended.

    def test_a_kernel_in_which_it_does_nothing_is_told(self):
        self.assertIn('NO difference', self.run_it('--', 'true', measured=((0.1, 0.2),) * 2)[2])
        status, out, err = self.run_it('--', 'echo', 'ran', measured=(None,))
        self.assertEqual((status, out), (2, ''))
        self.assertIn('the command did not run', err)

    def test_the_probe_measures_a_change(self):
        median, late = hold_links.measured()
        self.assertTrue(0 < median <= late)


if __name__ == '__main__':
    unittest.main()
