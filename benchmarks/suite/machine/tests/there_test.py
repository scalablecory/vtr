#!/usr/bin/env python3
"""What the suite's calls to the databases in their machine do: the connection (../control.py), the
calls over it (../there.py) and who takes them there (../serve.py). No machine and no database runs.

Usage: there_test.py
"""
import contextlib
import io
import itertools
import json
import os
import pathlib
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

MACHINE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [MACHINE, os.path.dirname(MACHINE)]
import consumed  # noqa: E402
import control  # noqa: E402
import database  # noqa: E402
import in_hyperv  # noqa: E402
import serve  # noqa: E402
import there  # noqa: E402

# An ssh whose master is a file. Like the real one it doesn't become a master where such a file is.
SSH = '''#!/usr/bin/env python3
import os, sys
words = sys.argv[1:]
master = words[words.index('-S') + 1]
with open(os.path.join(os.path.dirname(__file__), 'calls'), 'a', encoding='utf-8') as calls:
    calls.write(' '.join(words) + chr(10))
def alive():
    return os.path.exists(master) and open(master, encoding='utf-8').read() == 'alive'
if '-M' in words and not os.path.exists(master):
    open(master, 'w', encoding='utf-8').write('alive')
    sys.stdin.read()  # it ends with its command, `cat`
elif '-M' not in words and not alive():
    sys.exit(255)
'''


# Connects by a thread, says who has the connection, and waits to be killed.
KILLED = '''import sys, threading, time
sys.path[:0] = [%r]
import control
way = control.Control('key', 'ssh-ed25519 AAAA', ['-p', '7'])
each = threading.Thread(target=way.connect)
each.start()
each.join()
print(way.master.pid, flush=True)
time.sleep(20)
'''


def lives(pid):
    """A program that has ended may still be a zombie, which no process here collects."""
    try:
        return pathlib.Path('/proc/%d/stat' % pid).read_text('ascii').rpartition(')')[2][1] != 'Z'
    except (FileNotFoundError, ProcessLookupError):
        return False


def end_by_force(pid):
    with contextlib.suppress(ProcessLookupError):
        os.kill(pid, signal.SIGKILL)


def folder_of(test):
    return test.enterContext(tempfile.TemporaryDirectory(prefix='there-test-'))


class Connection(unittest.TestCase):
    def setUp(self):
        folder = folder_of(self)
        self.calls = pathlib.Path(folder, 'calls')
        ssh = pathlib.Path(folder, 'ssh')
        ssh.write_text(SSH, encoding='utf-8')
        ssh.chmod(0o755)
        self.enterContext(mock.patch.dict(
            os.environ, PATH=folder + os.pathsep + os.environ['PATH']))
        self.way = control.Control('key', 'ssh-ed25519 AAAA', ['-p', '7'])
        self.addCleanup(self.way.close)

    def masters(self):
        """The calls that made a connection."""
        return [line for line in self.calls.read_text(encoding='utf-8').splitlines()
                if ' -M ' in line]

    def test_one_that_was_killed_is_made_again_with_all_its_sockets(self):
        self.way.forward('/here', '/there')
        self.way.forward('/gone', '/there')
        self.way.end_forward('/gone', '/there')
        self.way.run('true')
        self.assertEqual(len(self.masters()), 1)
        pathlib.Path(self.way.path('master')).write_text('killed', encoding='utf-8')
        self.way.run('true')
        self.assertEqual(len(self.masters()), 2)
        self.assertIn('-L /here:/there', self.masters()[1])
        self.assertNotIn('/gone', self.masters()[1])

    def test_a_proxy_that_keeps_its_errors_open_is_not_waited_for(self):
        ssh = pathlib.Path(self.calls.parent, 'ssh')
        ssh.write_text(SSH.replace("write('alive')\n", "write('alive')\n    import subprocess\n"
                                   "    subprocess.Popen(['sleep', '15'])\n"), encoding='utf-8')
        begun = time.monotonic()
        self.way.connect()
        self.assertLess(time.monotonic() - begun, 10)
        self.assertEqual(len(self.masters()), 1)

    def test_a_program_that_is_killed_leaves_no_connection(self):
        """It would keep the machine up: that ends only without any."""
        program = subprocess.Popen(
            [sys.executable, '-c', KILLED % MACHINE], stdout=subprocess.PIPE, text=True)
        self.addCleanup(program.stdout.close)
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        master = int(program.stdout.readline())
        self.addCleanup(end_by_force, master)
        time.sleep(0.3)  # the thread that made it has ended: the connection is the program's
        self.assertTrue(lives(master))
        self.assertNotEqual(os.getsid(master), os.getsid(program.pid), 'Ctrl-C would reach it')
        program.kill()
        end = time.monotonic() + 5
        while lives(master) and time.monotonic() < end:
            time.sleep(0.02)
        self.assertFalse(lives(master))

    def test_it_says_whether_the_machine_was_told_to_end(self):
        self.assertTrue(self.way.close(turn_off=True))
        calls = self.calls.read_text(encoding='utf-8')
        self.assertTrue(self.way.close(turn_off=True))
        self.assertEqual(self.calls.read_text(encoding='utf-8'), calls)
        lost = control.Control('key', 'ssh-ed25519 AAAA', ['-p', '7'])
        with mock.patch.object(lost, 'connect', side_effect=control.Lost):
            self.assertFalse(lost.close(turn_off=True))


# Stands for hv_run.py: a console in the runner's folder, then it runs until it is told.
RUN = '''import os, sys, time
folder = sys.argv[sys.argv.index('--runner') + 1] + '/out/r1-%d' % os.getpid()
os.makedirs(folder)
with open(folder + '/console.txt', 'w') as console:
    console.write(sys.argv[1])
while not os.path.exists(sys.argv[2]):
    time.sleep(0.02)
'''


class OnHyperV(unittest.TestCase):
    def test_ssh_gets_one_command_that_leads_to_the_relay(self):
        """As ssh starts it: by a shell, with `exec` before it."""
        folder = folder_of(self)
        there_, relay = pathlib.Path(folder, 'a folder'), pathlib.Path(folder, 'the relay')
        there_.mkdir()
        relay.write_text('#!/bin/sh\npwd\necho "$@"\n', encoding='utf-8')
        relay.chmod(0o755)
        with mock.patch.object(in_hyperv.relay, 'WINDOWS', str(there_)):
            way = in_hyperv.way_in(relay, 60, '172.20.0.9')
        said = subprocess.run(['sh', '-c', 'exec ' + way], capture_output=True, text=True,
                              check=False)
        self.assertEqual((said.stdout, said.stderr), ('%s\n60 tcp 172.20.0.9 22\n' % there_, ''))

    def leave(self, told, console='databases: address 172.20.0.9\n', why=None):
        """What is said while the machine is left, and before it has ended."""
        folder = folder_of(self)
        gone = os.path.join(folder, 'gone')
        its = object.__new__(in_hyperv.Machine)
        its.runner, its.earlier, its.seconds = folder, set(), 3600
        its.way = mock.Mock(**{'close.return_value': told})
        its.log = open(os.path.join(folder, 'log'), 'wb')
        its.process = subprocess.Popen([sys.executable, '-c', RUN, console, gone, '--runner',
                                        folder])
        self.addCleanup(its.process.wait)
        self.addCleanup(its.process.kill)
        while not its.console():
            time.sleep(0.02)
        said, waited = io.StringIO(), []

        def wait(patience):
            waited.append((patience, said.getvalue()))
        with (mock.patch.object(its.process, 'wait', wait),
              contextlib.redirect_stderr(said)):
            its.__exit__(None, why, None)
        return waited

    def waiting(self, code):
        """A start whose hv_run.py is this program instead; its machine has not begun."""
        its = object.__new__(in_hyperv.Machine)
        its.runner, its.earlier, its.seconds, its.way = folder_of(self), set(), 3600, None
        its.log = self.enterContext(tempfile.TemporaryFile())
        its.process = subprocess.Popen([sys.executable, '-c', code], stdout=its.log,
                                       stderr=its.log)
        self.addCleanup(its.process.wait)
        self.addCleanup(its.process.kill)
        return its

    def test_a_machine_that_has_not_begun_never_begins_once_it_is_left(self):
        its, begun = self.waiting('import time\ntime.sleep(15)'), time.monotonic()
        with contextlib.redirect_stderr(io.StringIO()) as said:
            its.__exit__(None, None, None)
        self.assertEqual((its.process.poll(), said.getvalue()), (-signal.SIGTERM, ''))
        self.assertLess(time.monotonic() - begun, 10)

    def test_a_machine_that_a_run_without_a_lock_has_is_told(self):
        its = self.waiting('print("hv_run: vtr-test is in use since 12:41 (run r1-2)")\n'
                           'raise SystemExit(3)')
        with self.assertRaisesRegex(database.Missing, r'^vtr-test is in use since 12:41 \(run r1'):
            its.control()

    def test_a_machine_that_was_told_to_end_is_waited_for_in_silence(self):
        self.assertEqual(self.leave(True), [(in_hyperv.END, '')])

    def test_a_lost_control_is_said_before_the_wait(self):
        ((patience, said),) = self.leave(False, why=control.Lost('ssh is gone'))
        self.assertEqual(patience, in_hyperv.ALONE)
        self.assertIn('ssh is gone', said)
        self.assertIn('ten minutes after its last connection', said)

    def test_a_machine_that_went_by_itself_is_named(self):
        ((_, said),) = self.leave(False, 'databases: ended: nobody controlled this machine\n')
        self.assertIn('turned itself off: nobody controlled', said)


class There(unittest.TestCase):
    """there.Databases.call() over a socket that a thread answers."""

    def ask(self, *answers):
        """What a call gives when each connection gets the next of `answers`; and what was asked."""
        its = object.__new__(there.Databases)
        its.way, its.name = mock.Mock(), 'shop'
        its.calls = os.path.join(folder_of(self), 'calls')
        asked = []

        def answer():
            for each in answers:
                line, _ = listener.accept()
                with line, line.makefile('rw', encoding='utf-8') as file:
                    asked.append(json.loads(file.readline()))
                    file.write(each)
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(its.calls)
            listener.listen()
            listener.settimeout(10)
            thread = threading.Thread(target=answer)
            thread.start()
            try:
                return its.call('send_signal', name='memcached', sig=19), asked
            finally:
                thread.join()

    def test_it_asks_again_while_nobody_answers_yet(self):
        wanted = {'call': 'send_signal', 'name': 'memcached', 'sig': 19}
        self.assertEqual(self.ask('', '{"gave": 7}\n'), (7, [wanted, wanted]))

    def test_what_failed_there_fails_here_with_its_words(self):
        with self.assertRaisesRegex(database.Missing, 'no room'):
            self.ask('{"why": "no room"}\n')

    def test_the_first_reason_of_a_silence_is_told(self):
        log = '... LOG:  ready\n%s'
        full = 'PANIC:  could not write to file "pg_wal/xlogtemp.88": No space left on device'
        killed = 'Out of memory: Killed process 91 (python3)'
        clock = itertools.count(0, 30)
        for postgres, kernel, told in (
                (log % full + '\nmore', killed + ' total-vm:1kB', 'had no more room: ' + full),
                (log % '', killed + ' total-vm:1kB', 'had no more room: ' + killed),
                (log % '', 'eth0: up', 'does not answer: its unit said')):
            its = object.__new__(there.Databases)
            its.name, its.there, its.calls = 'shop', '/srv/shop', '/nowhere'
            its.way = mock.Mock()
            its.way.run = lambda *command, check=True, postgres=postgres, kernel=kernel: (
                postgres if command[0] == 'cat' else kernel if '-k' in command else 'its unit said')
            with (self.subTest(told), mock.patch.object(there.time, 'monotonic',
                                                        lambda: next(clock)),
                  self.assertRaises(control.Lost) as lost):
                its.call('stop')
            self.assertEqual(str(lost.exception), 'the databases\' machine ' + told)

    def test_what_they_take_of_the_disk_is_what_they_take_there(self):
        its = object.__new__(there.Databases)
        its.sockets, its.cluster = folder_of(self), '/nowhere'
        with open(os.path.join(its.sockets, 'load.log'), 'wb') as f:
            f.write(b'x' * 40_000)
        here = consumed.size_of(its.sockets)
        self.assertGreaterEqual(here, 40_000)
        its.call = {'takes': [7_000_000, 9_000, 500]}.get
        self.assertEqual(its.takes(), [7_000_000, 9_000, 500 + here])

    def test_the_files_that_go_there_need_no_other(self):
        folder = folder_of(self)
        for each in there.FILES:
            shutil.copy(os.path.join(there.SUITE, each), folder)
        done = subprocess.run([sys.executable, '-c', 'import serve, looks'], cwd=folder,
                              capture_output=True, text=True, check=False)
        self.assertEqual((done.returncode, done.stderr), (0, ''))

    def test_their_logs_come_here_unless_the_machine_is_gone(self):
        its = object.__new__(there.Databases)
        its.way, its.there, its.sockets = mock.Mock(), '/srv/shop', folder_of(self)
        for name in ('postgres.log', 'memcached.log'):
            with open(os.path.join(its.sockets, name), 'w', encoding='utf-8') as f:
                f.write('an earlier run')

        def run(*command):
            if command != ('cat', '/srv/shop/run/postgres.log'):
                raise control.Lost('gone')
            return 'said there'
        its.way.run = run
        postgres, memcached = its.logs()
        with open(postgres, encoding='utf-8') as f:
            self.assertEqual(f.read(), 'said there')
        self.assertFalse(os.path.exists(memcached))


class Serve(unittest.TestCase):
    def setUp(self):
        self.made = self.enterContext(mock.patch.object(database, 'Databases'))
        self.set = serve.Set('10.0.0.7', 25000, 26000)

    def test_they_get_the_address_the_ports_and_the_settings(self):
        self.set.answer('{"call": "start", "more": {"ssl": "off"}, "cold": 9}')
        self.made.assert_called_once_with(more={'ssl': 'off'}, cold=9)
        its = self.made.return_value
        self.assertEqual((its.host, its.postgres, its.memcached), ('10.0.0.7', 25000, 26000))
        its.start.assert_called_once_with()

    def test_a_start_that_failed_leaves_nothing_running(self):
        self.made.return_value.start.side_effect = database.Missing('no room')
        with self.assertRaises(database.Missing):
            self.set.answer('{"call": "start", "more": {}, "cold": 9}')
        self.made.return_value.stop.assert_called_once_with()

    def test_no_other_call_than_the_named_ones_is_made(self):
        self.set.answer('{"call": "start", "more": {}, "cold": 9}')
        with self.assertRaises(ValueError):
            self.set.answer('{"call": "run", "name": "initdb"}')
        self.made.return_value.run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
