"""tools/netns/cable_trial.py: a shell program on a network whose cable is pulled, in real
namespaces, without a DHCP server. Mutations: tools/tests/cable_trial_mutations.json."""
import argparse
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

_spec = importlib.util.spec_from_file_location(
    'cable_trial', Path(__file__).resolve().parents[1] / 'netns/cable_trial.py')
cable_trial = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cable_trial)

IP = shutil.which('ip')
NAMESPACES = subprocess.run(['unshare', '-Urnmupf', '--mount-proc', 'ip', 'tuntap', 'add', 'dev',
                             'x', 'mode', 'tap'], capture_output=True).returncode == 0
# Says what it sees of the cable.
WATCHES = '''echo begun
until ip link show tap0 | grep -q NO-CARRIER; do sleep 0.02; done; echo sees it out
while ip link show tap0 | grep -q NO-CARRIER; do sleep 0.02; done; echo sees it in; sleep 30'''
# An `ip` in front of the real one, which changes the cable some time after it was asked and ends
# some time after that, as on a busy computer.
SLOW_IP = '''#!/bin/sh
case "$*" in *carrier*) sleep 0.2; %s "$@"; status=$?; sleep 0.2; exit $status;; esac
exec %s "$@"
'''


def played(given, log):
    """sweep.trial without a network or a clock: the cable changes at the seconds that the network's
    command asks for, and the program says "back" 50 ms after it is in again, unless it was out
    for 0.7 to 1.5 s: a fault that a few lengths alone show. It says "back" at its start too,
    which is no answer to a cable's return."""
    now, out, lines = 0, None, [(given['later'], 'B', 'back')]
    for seconds, told in re.findall(r'sleep ([\d.]+); echo "(.*?)"', given['a']):
        now += float(seconds)
        lines.append((now, 'A', told))
        if told == 'the cable is out':
            out = now
        elif not 0.7 < now - out < 1.5:
            lines.append((now + 0.05, 'B', 'back'))
    Path(log).write_text(''.join('%6d %s %s\n' % (round(1000 * at), who, line)
                                 for at, who, line in sorted(lines)) + 'passed\n')
    return 'passed', 0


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


def run_it(program, *args):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        status = cable_trial.main([program, '--server', '', *args])
    return status, out.getvalue()


class Sweep(unittest.TestCase):
    def test_a_sweep_names_the_lengths_after_which_the_program_says_nothing(self):
        with tempfile.TemporaryDirectory() as d, \
                patch.object(cable_trial.sweep, 'trial', side_effect=played) as trial:
            status, out = run_it('x', '--cable', '0.1:off 0.2:on 0.3:off', '--outage', '0.3', '1.9',
                                 '0.8', '--good', '^back', '--after', '1', '--logs', d)
            self.assertEqual(sorted(p.name for p in Path(d).iterdir()),
                             ['0.3.log', '1.1.log', '1.9.log'])
            self.assertIn('    1.40 network  the cable is in\n', Path(d, '1.1.log').read_text())
        self.assertEqual((status, out), (1, '''out for 0.3 s: 0.05 s after the cable changed
out for 1.1 s: no such line in 1 s: the last came at 0.25 s, before that change, and a program \
that tells only what is new has nothing to say; see what the network says
out for 1.9 s: 0.05 s after the cable changed
cable_trial: 1 of 3 lengths without that line; each list is in %s
''' % d))
        self.assertEqual(sorted(round(call.args[0]['seconds'], 6) for call in trial.call_args_list),
                         [1.6, 2.4, 3.2])


@unittest.skipUnless(NAMESPACES, 'needs unprivileged namespaces with TAP devices')
class Trials(unittest.TestCase):
    def run_it(self, program, *args):
        return run_it(program, *args)

    def with_ip(self, text):
        """An `ip` of ours, TEXT, in front of the real one until the test ends."""
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        ours = Path(there.name, 'ip')
        ours.write_text(text)
        ours.chmod(0o755)
        path = patch.dict(os.environ, PATH='%s:%s' % (there.name, os.environ['PATH']))
        path.start()
        self.addCleanup(path.stop)

    def test_what_the_program_sees_comes_after_the_cable_did_it_in_one_list(self):
        self.with_ip(SLOW_IP % (IP, IP))
        status, out = self.run_it(opened(WATCHES), '--cable', '1:off 2:on', '--after', '1',
                                  '--good', 'sees it in')
        said = re.findall(r'(?m)^ +(-?\d+\.\d\d) (\w+)  (.*)$', out)
        self.assertEqual([line[1:] for line in said], [
            ('program', 'begun'), ('network', 'the cable is out'), ('program', 'sees it out'),
            ('network', 'the cable is in'), ('program', 'sees it in')], out)
        self.assertEqual(status, 0, out)

    def test_a_cable_that_stays_as_it_was_is_no_answer(self):
        self.with_ip('#!/bin/sh\ncase "$*" in *carrier*) exit 1;; esac\nexec %s "$@"\n' % IP)
        status, out = self.run_it(opened('echo begun; sleep 30'), '--cable', '0.2:off', '--after',
                                  '0.2')
        self.assertEqual((status, out.splitlines()[-1]), (2, 'the cable did not change'), out)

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
