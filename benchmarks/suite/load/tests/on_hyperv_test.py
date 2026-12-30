#!/usr/bin/env python3
"""../../on_hyperv.py with an hv_run.py, a beside.exe and an image that are made up: what the image
is given, who learns the secrets, how a start fails, and that a machine is told to end. Nothing
runs on Windows, and no machine starts.

Usage: on_hyperv_test.py
"""
import contextlib
import io
import json
import os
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
# console's text, and ../stop is what the made-up joiner tells the machine by. It ends with the
# program that started it too: a case that ends deletes the folder, and ../stop perhaps unseen.
RUN = '''
import json, os, sys, time
parent = os.getppid()
base = os.path.dirname(os.path.abspath(__file__))
with open(sys.argv[1], encoding='utf-8') as disk, open(base + '/given', 'w') as out:
    json.dump([sys.argv[2:], json.load(disk)], out)
own = '%s/out/r9-%d' % (base, os.getpid())
os.makedirs(own)
with open(base + '/says') as says, open(own + '/console.txt', 'w') as console:
    console.write(says.read())
while not os.path.exists(base + '/stop') and os.getppid() == parent:
    time.sleep(0.02)
'''
JOIN = '''#!%s
import json, os, sys
base = os.path.dirname(os.path.abspath(__file__))
with open(base + '/joined', 'w') as out:
    json.dump([sys.argv[1:], sys.stdin.readline()], out)
if os.path.exists(base + '/refuses'):
    sys.exit('join: no such switch')
print('join: all are parked', flush=True)
sys.stdin.read()
open(base + '/stop', 'w').close()
''' % sys.executable
STORES = types.SimpleNamespace(postgres=5001, memcached=5002, each_way=5003)
ADDRESS = 'Hello\naddress 172.20.1.9 at 812 ms since power-on\n'


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='on-hyperv-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        for name, text in (('run.py', RUN), ('join', JOIN), ('image', 'IMAGE'), ('key', 'KEY\n'),
                           ('says', ADDRESS)):
            self.write(name, text)
        os.chmod(self.path('join'), 0o700)
        # The image is a list here: itself, and the words that were written into it.
        self.put(sys.modules, 'image', types.SimpleNamespace(
            written_into=lambda image, words: json.dumps([image.decode(), words]).encode()))
        self.put(sys.modules, 'mkvhdx', types.SimpleNamespace(
            gpt_disk=lambda esp: esp, fixed_vhdx=lambda disk: disk))
        for name, value in (('WINDOWS', '/'), ('START', 10), ('END', 10)):
            self.put(on_hyperv.__dict__, name, value)
        self.put(on_hyperv.beside.__dict__, 'of_ours', lambda: self.path('join'))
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
        return on_hyperv.Machine(start, STORES, {'--key': self.path('key')},
                                 ['--connections', '20'], [0, 2], self.log)

    def test_the_image_has_its_words_and_nobody_else_the_secrets(self):
        machine = self.machine()
        self.assertEqual(machine.address('--listen-tls'), '172.20.1.9:443')
        self.assertIsNone(machine.poll())
        options, (image, words) = json.loads(self.read('given'))
        joined, line = json.loads(self.read('joined'))
        secrets = line.strip()
        self.assertEqual(len(bytes.fromhex(secrets)), 64)
        self.assertEqual(image, 'IMAGE')
        self.assertEqual(words, [
            '--listen', '0.0.0.0:80', '--listen-h2c', '0.0.0.0:8080', '--listen-tls',
            '0.0.0.0:443', '--parked', '0.0.0.0:49152', '--parked-secrets', secrets, '--key',
            'KEY\n', '--connections', '20'])
        # It got two processors, 0 and 2: a core for each, and connections that wait at each.
        self.assertEqual(joined, ['join', '5', '172.20.1.9:49152-49153', 'p:50:127.0.0.1:5001',
                                  'm:2:127.0.0.1:5003/each-way'])
        self.assertIn('--network', options)
        self.assertEqual(options[options.index('--cores') + 1], '2')
        self.assertEqual(options[options.index('--until') + 1], 'shop: ended')
        self.assertNotIn(secrets, ' '.join(options) + self.read('log'))
        self.assertEqual(sorted(os.listdir(self.folder)), [
            'given', 'image', 'join', 'joined', 'key', 'log', 'out', 'run.py', 'says'])
        machine.kill()
        machine.wait()
        self.assertEqual(machine.poll(), 0)

        again = self.machine_after_an_end()
        self.assertNotEqual(json.loads(self.read('joined'))[1].strip(), secrets)
        again.kill()
        again.wait()

    def test_each_core_has_a_port_and_its_part_of_the_connections(self):
        self.assertEqual([on_hyperv.parked(cores)['p'] for cores in (1, 2, 3, 8)],
                         [100, 50, 34, 13])
        here = on_hyperv.Here(['program'])
        here.take(8)
        self.assertEqual((here.cores, len(here.ports)), (['--cores', '8'], 4))
        # The shop takes them there alone.
        self.assertGreaterEqual(here.ports[-1], 49152)
        self.assertLessEqual(here.ports[-1] + 7, 65535)
        here.take(1)
        self.assertEqual(here.cores, [])
        first = on_hyperv.ports_in_a_row(1)
        with socket.create_server(('127.0.0.1', first)):
            drawn = iter([first - 1, first + 1])
            self.put(on_hyperv.random.__dict__, 'randrange', lambda *_: next(drawn))
            # Of the first two that are drawn one is taken.
            self.assertEqual(on_hyperv.ports_in_a_row(2), first + 1)

    def machine_after_an_end(self):
        os.remove(self.path('stop'))
        return self.machine()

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
        self.assertFalse(os.path.exists(self.path('joined')))

    def test_a_machine_without_an_address_is_not_waited_for_all_day(self):
        self.write('says', 'Hello\n')
        self.put(on_hyperv.__dict__, 'START', 0.5)
        self.put(on_hyperv.__dict__, 'END', 0.5)
        began, said = time.monotonic(), io.StringIO()
        with self.assertRaisesRegex(database.Missing, 'has not said an address in 0 s'), \
                contextlib.redirect_stderr(said):
            self.machine()
        self.assertLess(time.monotonic() - began, 5)
        self.assertIn('Hyper-V ends it 30 minutes after its start', said.getvalue())

    def test_a_joiner_that_refuses_is_the_reason(self):
        self.write('refuses', '')
        self.put(on_hyperv.__dict__, 'START', 1)
        self.put(on_hyperv.__dict__, 'END', 0.1)
        began, said = time.monotonic(), io.StringIO()
        with self.assertRaisesRegex(database.Missing, 'join: no such switch'), \
                contextlib.redirect_stderr(said):
            self.machine()
        # Nobody told it, so it got the time after which it ends by itself.
        self.assertGreater(time.monotonic() - began, 1.1)
        self.assertIn('did not end', said.getvalue())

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

    def test_without_its_joiner_the_machine_counts_as_ended(self):
        machine = self.machine()
        machine.joiner.kill()
        machine.joiner.wait()
        self.assertIsNotNone(machine.poll())
        self.write('stop', '')
        machine.kill()
        machine.wait()


if __name__ == '__main__':
    unittest.main()
