"""tools/netns/cable_trial.py: a shell program on a network whose cable is pulled, in real
namespaces, without a DHCP server. Mutations: tools/tests/cable_trial_mutations.json."""
import argparse
import contextlib
import importlib.util
import io
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

_spec = importlib.util.spec_from_file_location(
    'cable_trial', Path(__file__).resolve().parents[1] / 'netns/cable_trial.py')
cable_trial = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cable_trial)

NAMESPACES = subprocess.run(['unshare', '-Urnmupf', '--mount-proc', 'ip', 'tuntap', 'add', 'dev',
                             'x', 'mode', 'tap'], capture_output=True).returncode == 0
# Says "back" when the cable is in again, unless it was out for 0.7 to 1.5 s: a fault that a few
# lengths alone show. It says "back" at its start too, which is no answer to a cable's return.
WATCHES = r'''echo back; since=0; while sleep 0.05; do
  now=$(date +%s%3N)
  if ip link show tap0 | grep -q NO-CARRIER; then [ $since -gt 0 ] || since=$now;
  elif [ $since -gt 0 ]; then
    out=$((now - since)); since=0; [ $out -gt 700 ] && [ $out -lt 1500 ] || echo back
  fi; done'''


def opened(words):
    """`words` as a program that has tap0 open, without which it has no carrier."""
    return ("exec python3 -c \"import fcntl, struct, subprocess, sys; "
            "f = open('/dev/net/tun', 'r+b', buffering=0); "
            "fcntl.ioctl(f, 0x400454ca, struct.pack('16sH22x', b'tap0', 0x1002)); "
            "sys.exit(subprocess.call(['sh', '-c', sys.argv[1]]))\" '%s'" % words)


class Arguments(unittest.TestCase):
    def test_the_list_of_the_cable(self):
        self.assertEqual(cable_trial.cable('3:off 14.5:on'), [(3, 'off'), (14.5, 'on')])
        for text in ('', '3', '3:out', '3:off 3:on', '3:off 2:on', '-1:off'):
            with self.assertRaises(argparse.ArgumentTypeError, msg=text):
                cable_trial.cable(text)

    def test_what_makes_no_sense_is_a_usage_error(self):
        for args in (['3:on', '--outage', '1', '2', '1', '--good', 'x'],
                     ['3:off', '--outage', '1', '2', '1'],
                     ['3:off', '--outage', '0', '2', '1', '--good', 'x'],
                     ['3:off', '--outage', '1', '2', '0', '--good', 'x']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
                cable_trial.main(['true', '--cable', *args])
            self.assertEqual(e.exception.code, 2)


@unittest.skipUnless(NAMESPACES, 'needs unprivileged namespaces with TAP devices')
class Trials(unittest.TestCase):
    def run_it(self, program, *args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            status = cable_trial.main([program, '--server', '', *args])
        return status, out.getvalue()

    def test_both_logs_are_one_by_time(self):
        status, out = self.run_it(opened('echo begun; sleep 0.6; echo later; sleep 30'), '--cable',
                                  '0.3:off 1:on', '--after', '0.2')
        self.assertEqual(status, 0, out)
        said = re.findall(r'(?m)^ +(-?\d+\.\d\d) (\w+)  (.*)$', out)
        self.assertEqual([line[1:] for line in said], [
            ('program', 'begun'), ('network', 'the cable is out'), ('program', 'later'),
            ('network', 'the cable is in')])
        self.assertAlmostEqual(float(said[1][0]), 0.6, delta=0.3)  # it is asked for at 0.3
        self.assertLess(float(said[0][0]), float(said[1][0]))
        self.assertAlmostEqual(float(said[3][0]) - float(said[1][0]), 0.7, delta=0.25)

    def test_a_sweep_names_the_lengths_after_which_the_program_says_nothing(self):
        with tempfile.TemporaryDirectory() as d:
            status, out = self.run_it(opened(WATCHES), '--cable', '0.3:off', '--outage', '0.3',
                                      '1.9', '0.8', '--good', '^back', '--after', '1', '--logs', d)
            self.assertEqual(sorted(p.name for p in Path(d).iterdir()),
                             ['0.3.log', '1.1.log', '1.9.log'])
            self.assertIn(' network  the cable is in\n', Path(d, '1.1.log').read_text())
        self.assertEqual(status, 1, out)
        self.assertRegex(out, r'^out for 0\.3 s: 0\.\d\d s after the cable changed\n'
                              r'out for 1\.1 s: no such line in 1 s: the last came at -?0\.\d\d s, '
                              r'before that change, .*\n'
                              r'out for 1\.9 s: 0\.\d\d s after the cable changed\n'
                              r'cable_trial: 1 of 3 lengths without that line; each list is in ')

    def test_a_line_that_never_came_may_need_more_time(self):
        status, out = self.run_it(opened('echo begun; sleep 30'), '--cable', '0.2:off', '--after',
                                  '0.2', '--good', 'back')
        self.assertEqual((status, out.splitlines()[-1]), (
            1, 'no such line in 0.2 s: a longer --after may show it'), out)

    def test_a_program_that_fails_is_no_answer(self):
        status, out = self.run_it('echo oh; exit 3', '--cable', '0.2:off', '--good', 'oh')
        self.assertEqual((status, out.splitlines()[-1]), (2, 'the program ended with 3'), out)


if __name__ == '__main__':
    unittest.main()
