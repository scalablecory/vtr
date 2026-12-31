#!/usr/bin/env python3
"""../../on_hyperv.py with an hv_run.py, a curl.exe and an image that are made up: what the image is
given, how a start fails, and that a machine is told to end. Nothing runs on Windows, and no
machine starts.

Usage: on_hyperv_test.py
"""
import contextlib
import io
import json
import os
import signal
import socket
import subprocess
import sys
import tempfile
import time
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import database  # noqa: E402
import on_hyperv  # noqa: E402

# hv_run.py's part: a folder of its own with the console, until the machine ends. ../says has the
# console's text, and ../stop is what the made-up curl.exe tells the machine by. It ends with the
# program that started it too: a case that ends deletes the folder, and ../stop perhaps unseen.
RUN = '''
import json, os, sys, time
parent = os.getppid()
base = os.path.dirname(os.path.abspath(__file__))
with open(sys.argv[1], encoding='utf-8') as disk, open(base + '/given', 'w') as out:
    json.dump([sys.argv[2:], json.load(disk)], out)
if os.path.exists(base + '/in use'):  # by a run that has no lock
    print('hv_run: vtr-test is in use since 12:41 (run r1-2)', file=sys.stderr)
    sys.exit(3)
while os.path.exists(base + '/ignored') and os.getppid() == parent:  # the runner never begins it
    time.sleep(0.02)
own = '%s/out/r9-%d' % (base, os.getpid())
os.makedirs(own)
with open(base + '/says') as says, open(own + '/console.txt', 'w') as console:
    console.write(says.read())
while not os.path.exists(base + '/stop') and os.getppid() == parent:
    time.sleep(0.02)
'''
# The connection comes, and the machine hangs up on it: an error for curl.
CALL = '''#!%s
import os, sys
base = os.path.dirname(os.path.abspath(__file__))
with open(base + '/called', 'w') as out:
    out.write(sys.argv[-1])
if not os.path.exists(base + '/deaf'):
    open(base + '/stop', 'w').close()
sys.exit(52)
''' % sys.executable
# In the place of image.py: it listens at the port of --end-at.
HERE_RUN = '''
import json, socket, sys
words = sys.argv[1:]
host, port = words[words.index('--end-at') + 1].split(':')
with socket.create_server((host, int(port))) as door:
    print(json.dumps(words), flush=True)
    print('address 10.0.2.15 at 5 ms since power-on', flush=True)
    door.accept()[0].close()
if '--cores' in words:
    print('network adapter: frames of each core: 0:7 1:5; the fullest has 116% of the mean')
print('shop: ended')
'''
ADDRESS = 'Hello\naddress 172.20.1.9 at 812 ms since power-on\n'
# As hal/hyperv-board writes them (detail/lanes_on_bus.hpp).
CHANNELS = 'network adapter: 2 channels for 4 cores; core:channel 0:0 1:1 2:0 3:1'
FRAMES = ('network adapter: frames of each core: 0:52 1:48 2:9 3:11; the fullest has 173% of the '
          'mean')


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='on-hyperv-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        for name, text in (('run.py', RUN), ('curl', CALL), ('image', 'IMAGE'), ('key', 'KEY\n'),
                           ('says', ADDRESS)):
            self.write(name, text)
        os.chmod(self.path('curl'), 0o700)
        # The image is a list here: itself, and the words that were written into it.
        self.put(sys.modules, 'image', types.SimpleNamespace(
            written_into=lambda image, words: json.dumps([image.decode(), words]).encode()))
        self.put(sys.modules, 'mkvhdx', types.SimpleNamespace(
            gpt_disk=lambda esp: esp, fixed_vhdx=lambda disk: disk))
        for name, value in (('WINDOWS', '/'), ('START', 10), ('END', 10),
                            ('CURL', self.path('curl'))):
            self.put(on_hyperv.__dict__, name, value)
        locks = tempfile.TemporaryDirectory(prefix='on-hyperv-test-')
        self.addCleanup(locks.cleanup)
        self.put(on_hyperv.hv_run.__dict__, 'LOCKS', locks.name)  # a real run has the others
        self.log = open(self.path('log'), 'wb')  # noqa: SIM115 - for the whole case
        self.addCleanup(self.log.close)
        self.addCleanup(self.write, 'stop', '')  # whatever a case left

    def put(self, where, name, value):
        if name in where:
            self.addCleanup(where.__setitem__, name, where[name])
        else:
            self.addCleanup(where.pop, name)
        where[name] = value

    def path(self, name):
        return os.path.join(self.folder, name)

    def write(self, name, text):
        with open(self.path(name), 'w', encoding='utf-8') as f:
            f.write(text)

    def read(self, name):
        with open(self.path(name), encoding='utf-8') as f:
            return f.read()

    def machine(self):
        start = on_hyperv.HyperV(self.path('image'), [sys.executable, self.path('run.py')],
                                 self.folder)
        return on_hyperv.Machine(start, {'--key': self.path('key')},
                                 ['--postgres', '192.0.2.1:25432', '--connections', '20'], 2,
                                 self.log)

    def test_the_image_has_its_words_and_a_connection_ends_it(self):
        machine = self.machine()
        self.assertEqual(machine.address('--listen-tls'), '172.20.1.9:443')
        self.assertIsNone(machine.poll())
        options, (image, words) = json.loads(self.read('given'))
        self.assertEqual(image, 'IMAGE')
        self.assertEqual(words, [
            '--listen', '0.0.0.0:80', '--listen-h2c', '0.0.0.0:8080', '--listen-tls',
            '0.0.0.0:443', '--end-at', '0.0.0.0:9000', '--key', 'KEY\n', '--postgres',
            '192.0.2.1:25432', '--connections', '20'])
        self.assertIn('--network', options)
        self.assertEqual(options[options.index('--cores') + 1], '2')
        self.assertEqual(options[options.index('--until') + 1], 'shop: ended')
        self.assertEqual(sorted(os.listdir(self.folder)), [
            'curl', 'given', 'image', 'key', 'log', 'out', 'run.py', 'says'])
        machine.kill()
        self.assertEqual(self.read('called'), 'http://172.20.1.9:9000/')
        machine.wait()
        self.assertEqual(machine.poll(), 0)
        os.remove(self.path('called'))
        machine.kill()  # it has ended: another machine may have its address now
        self.assertFalse(os.path.exists(self.path('called')))

    def test_a_machine_that_another_run_has_is_told_at_once(self):
        began = time.monotonic()
        with (on_hyperv.hv_run.hold('vtr-test'),
              self.assertRaisesRegex(on_hyperv.InUse, r'^vtr-test is in use since \d\d:\d\d \(')):
            self.machine()
        self.assertLess(time.monotonic() - began, 5)  # nobody waits the 10 s of a start
        self.assertFalse(os.path.exists(self.path('given')))
        # One that has no lock is found by hv_run.py, which says so and ends.
        self.write('in use', '')
        with self.assertRaisesRegex(on_hyperv.InUse, r'^vtr-test is in use since 12:41 \(run r1-2'):
            self.machine()

    def test_a_start_that_is_given_up_before_its_machine_began_ends_its_program(self):
        """Else it would start a machine once the other run is over."""
        self.write('ignored', '')
        self.put(on_hyperv.__dict__, 'START', 0.5)
        made, real = [], on_hyperv.hv_run.started
        self.put(on_hyperv.hv_run.__dict__, 'started',
                 lambda *words, **options: made.append(real(*words, **options)) or made[0])
        with self.assertRaisesRegex(database.Missing, 'has not said an address'):
            self.machine()
        self.assertEqual(made[0].poll(), -signal.SIGTERM)

    def test_a_program_in_wsl_is_ended_the_same_way(self):
        self.write('here.py', HERE_RUN)
        for cores in (1, 2):
            start = on_hyperv.Here([sys.executable, self.path('here.py')])
            with open(self.path('here.log'), 'wb') as log:
                machine = on_hyperv.Machine(start, {}, ['--connections', '20'], cores, log)
            words = json.loads(self.read('here.log').splitlines()[0])
            self.assertEqual(words[:-10], ['--cores', '2'] if cores == 2 else [])
            self.assertEqual(words[-10:], [
                '--listen', machine.address('--listen'), '--listen-h2c',
                machine.address('--listen-h2c'), '--listen-tls', machine.address('--listen-tls'),
                '--end-at', machine.address('--end-at'), '--connections', '20'])
            self.assertTrue(machine.address('--end-at').startswith('127.0.0.1:'))
            machine.kill()
            machine.wait()
            self.assertEqual(machine.poll(), 0)  # by itself, and not by a signal
            # What it says after it was told to end is there too.
            self.assertEqual(machine.of_each_core, [
                'network adapter: frames of each core: 0:7 1:5; the fullest has 116% of the mean'
            ] if cores == 2 else [])

    def test_what_a_machine_says_of_each_cores_network_is_kept_once_it_ended(self):
        other = 'network adapter: none was found in 5 s\n'
        for says, kept in ((ADDRESS + other, []),
                           ('%s\n%s%s%s\n%s\nshop: ended\n' % (
                               CHANNELS, ADDRESS, other, CHANNELS, FRAMES), [CHANNELS, FRAMES])):
            with contextlib.suppress(FileNotFoundError):
                os.remove(self.path('stop'))
            self.write('says', says)
            machine = self.machine()
            self.assertEqual(machine.of_each_core, [])
            machine.kill()
            machine.wait()
            self.assertEqual(machine.of_each_core, kept)

    def test_an_earlier_run_of_the_same_number_is_not_this_one(self):
        start = on_hyperv.HyperV('image', runner=self.folder)
        for run, text in (('r1-7', 'address 172.20.0.1 at 1 ms\n'), ('r2-17', 'another\n')):
            os.makedirs(self.path('out/' + run))
            self.write('out/%s/console.txt' % run, text)
        start.earlier = set(start.runs('*'))
        self.assertEqual(len(start.earlier), 2)
        start.process = types.SimpleNamespace(pid=7)
        self.assertEqual(start.console(), '')
        os.makedirs(self.path('out/r3-7'))
        self.write('out/r3-7/console.txt', ADDRESS)
        self.assertEqual(start.host(), '172.20.1.9')

    def test_a_machine_that_fails_says_why(self):
        self.write('says', 'Hello\nshop: no card for the network\n')
        self.write('stop', '')
        with self.assertRaisesRegex(database.Missing, 'ended: no card for the network;'):
            self.machine()
        self.assertFalse(os.path.exists(self.path('called')))

    def test_a_machine_without_an_address_is_not_waited_for_all_day(self):
        self.write('says', 'Hello\n')
        self.put(on_hyperv.__dict__, 'START', 0.5)
        self.put(on_hyperv.__dict__, 'END', 0.5)
        began, said = time.monotonic(), io.StringIO()
        with self.assertRaisesRegex(database.Missing, 'has not said an address in 0 s'), \
                contextlib.redirect_stderr(said):
            self.machine()
        self.assertLess(time.monotonic() - began, 5)
        # Its program was not ended: it has the machine's lock for as long as that runs.
        self.assertIn('Hyper-V ends it 30 minutes after its start', said.getvalue())

    def test_a_machine_that_does_not_end_when_it_is_told_to_is_told_of(self):
        self.write('deaf', '')
        machine, said = self.machine(), io.StringIO()
        self.put(on_hyperv.__dict__, 'END', 0.1)
        began = time.monotonic()
        with contextlib.redirect_stderr(said):
            machine.kill()
            machine.wait()
        self.assertLess(time.monotonic() - began, 5)  # the 10 s of a start are not added
        self.assertIn('did not end', said.getvalue())
        self.assertIsNone(machine.poll())

    def test_the_made_up_machine_ends_with_the_program_that_started_it(self):
        self.write('disk', '{}')
        # It stays while its starter is there, and nobody writes the word by which it is stopped.
        starter = ('import os, subprocess, sys, time\n'
                   'its = subprocess.Popen(sys.argv[1:], stdout=subprocess.DEVNULL)\n'
                   'while not os.path.exists(%r):\n    time.sleep(0.01)\n'
                   'time.sleep(0.2)\n'
                   'print(its.pid, its.poll(), flush=True)\n' % self.path('out'))
        said = subprocess.run([sys.executable, '-c', starter, sys.executable, self.path('run.py'),
                               self.path('disk')], stdout=subprocess.PIPE, text=True, timeout=10,
                              check=True).stdout.split()
        self.assertEqual(said[1], 'None')

        def runs():
            """One that has ended is a zombie (Z) until whoever adopted it collects it."""
            try:
                with open('/proc/%s/stat' % said[0], encoding='utf-8') as stat:
                    return stat.read().rpartition(') ')[2][0] != 'Z'
            except (FileNotFoundError, ProcessLookupError):
                return False
        until = time.monotonic() + 5
        while runs() and time.monotonic() < until:
            time.sleep(0.02)
        self.assertFalse(runs())


if __name__ == '__main__':
    unittest.main()
