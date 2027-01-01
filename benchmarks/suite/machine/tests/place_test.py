#!/usr/bin/env python3
"""Where a run has its databases (../place.py), and what is done to their network (../wire.py). No
machine runs: a stand-in answers for it.

Usage: place_test.py
"""
import contextlib
import io
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

MACHINE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [MACHINE, os.path.dirname(MACHINE)]
import control  # noqa: E402
import database  # noqa: E402
import in_hyperv  # noqa: E402
import place  # noqa: E402
import suite  # noqa: E402
import suite_check  # noqa: E402
import wire  # noqa: E402

SYN, ACK = 2, 16
ROUTE = 'default via 172.20.0.1 dev eth0 proto dhcp src 172.20.0.7 metric 1024\n'
OWN = ('qdisc noqueue 0: dev lo root refcnt 2\nqdisc mq 0: dev eth0 root\n'
       'qdisc fq_codel 0: dev eth0 parent :1 limit 10240p\n')


def segment(port, number, data=b'', flags=ACK, padding=b''):
    """A frame from a client, as Ethernet has it."""
    tcp = struct.pack('>HHIIBBHHH', port, 5432, number % 2**32, 0, 8 << 4, flags, 100, 0, 0)
    tcp += bytes(12) + data
    ip = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(tcp), 0, 0, 64, 6, 0, bytes([10, 0, 0, 2]),
                     bytes([10, 0, 0, 3]))
    return bytes(14) + ip + tcp + padding


def capture(*frames, link=1):
    return struct.pack('<IHHiIII', wire.PCAP, 2, 4, 0, 0, 262144, link) + b''.join(
        struct.pack('<IIII', 0, 0, len(frame), len(frame)) + frame for frame in frames)


class TakenDown(unittest.TestCase):
    def test_each_byte_once_and_in_its_order(self):
        start = 2**32 - 3  # the numbers begin again at 0 in the middle
        self.assertEqual(wire.taken_down(capture(
            segment(7, start, flags=SYN), segment(7, start + 1, b'ab'),
            segment(7, start + 7, b'gh'), segment(7, start + 3, b'cdef'),
            segment(7, start + 1, b'ab'), segment(7, start + 5, b'efgh'))), b'abcdefgh')

    def test_an_acknowledgement_has_no_bytes_though_its_frame_is_filled_up(self):
        self.assertEqual(wire.taken_down(capture(segment(7, 5, b'ab'), segment(
            7, 7, padding=b'xxxxxx'), segment(7, 7, b'cd'))), b'abcd')

    def test_connections_come_one_after_the_other(self):
        self.assertEqual(wire.taken_down(capture(
            segment(7, 5, b'a1'), segment(8, 900, b'b1'), segment(7, 7, b'a2'),
            segment(8, 902, b'b2'),
            # The same port again is another connection.
            segment(7, 70, flags=SYN), segment(7, 71, b'c'))), b'a1a2cb1b2')

    def test_what_is_missing_is_told(self):
        with self.assertRaisesRegex(control.Lost, 'missed 3 bytes'):
            wire.taken_down(capture(segment(7, 5, b'ab'), segment(7, 10, b'cd')))

    def test_a_file_of_another_kind_is_refused(self):
        with self.assertRaisesRegex(control.Lost, 'not known'):
            wire.taken_down(capture(link=113))


class Way:
    """In place of control.Control. `says` has the answers by a word of the command."""

    def __init__(self, **says):
        self.says, self.asked = says, []

    def run(self, *command, **_):
        self.asked.append(' '.join(command))
        return next((text for word, text in self.says.items() if word in self.asked[-1]), '')


def network(queues=OWN, routes=ROUTE, captures='0\n'):
    return Way(qdisc='%s\n%s\n%s' % (queues, routes, captures))


class Network(unittest.TestCase):
    def test_a_system_as_it_is_may_be_measured(self):
        self.assertEqual(wire.what_is_set(network()), '')

    def test_each_thing_of_ours_is_seen(self):
        for way, words in (
                (network(OWN + 'qdisc prio 5e: dev eth0 root\n'), 'not its own (prio)'),
                (network(OWN + 'qdisc netem 5f: dev eth0 parent 5e:4 delay 400ms\n'), '(netem)'),
                (network(routes=ROUTE + '172.20.0.0/20 dev eth0 initcwnd 1000\n'), 'begin with'),
                (network(captures='1\n'), 'tcpdump runs')):
            with self.subTest(words):
                self.assertIn(words, wire.what_is_set(way))

    def test_a_start_that_would_be_measured_with_them_is_refused(self):
        its = place.Place({'at': 'a', 'address': 'a', 'ports': None})
        its.way = network()
        its.refuse_faults()
        its.way = network(captures='2\n')
        with self.assertRaisesRegex(database.Missing, 'not to be measured: tcpdump'):
            its.refuse_faults()

    def test_the_delay_goes_whatever_happens_meanwhile(self):
        way = Way(route=ROUTE)
        with self.assertRaises(ZeroDivisionError), wire.Wire(way, 5432).holding(0.01):
            self.assertIn('netem delay 10ms', way.asked[-1])
            self.assertIn('sport 5432', way.asked[-1])
            raise ZeroDivisionError
        self.assertEqual(way.asked[-1], 'tc filter del dev eth0 parent 5e:')

    def test_the_card_keeps_its_queue_while_a_server_is_connected(self):
        """One that gets another loses what it is sending just then."""
        way = Way(route=ROUTE)
        its = wire.Wire(way, 5432)
        self.assertIn('qdisc add dev eth0 root', way.asked[-1])
        before = len(way.asked)
        with its.holding(0.01):
            pass
        for command in way.asked[before:]:
            self.assertNotIn('qdisc add', command)
            self.assertNotIn('qdisc del', command)
            self.assertNotIn(' root', command)

    def test_the_network_is_as_before_once_it_is_closed(self):
        way = Way(route=ROUTE)
        its = wire.Wire(way, 5432)
        self.assertIn('initcwnd 1000 quickack 1 ||', way.asked[-2])
        its.close()
        self.assertIn('tc qdisc del dev eth0 root', way.asked[-2])
        self.assertIn('dev eth0  ||', way.asked[-1])

    def test_a_capture_ends_whatever_happens_meanwhile(self):
        way = Way(route=ROUTE)
        with self.assertRaises(ZeroDivisionError), wire.Wire(way, 5432).noting():
            raise ZeroDivisionError
        self.assertEqual(way.asked[-1], 'systemctl stop capture-5432')


class Taking(unittest.TestCase):
    def setUp(self):
        self.folder = self.enterContext(tempfile.TemporaryDirectory(prefix='place-test-'))
        self.enterContext(mock.patch.dict(os.environ))
        os.environ.pop(place.NOTE, None)

    def test_a_machine_that_the_servers_cannot_reach_is_refused(self):
        for name, windows, words in (
                ('mine', True, 'takes one of vtr-test, vtr-databases, qemu, not "mine"'),
                ('qemu', True, 'on Windows do not reach'),
                ('vtr-test', False, 'in WSL do not reach'),
                ('vtr-databases', True, 'has no disk yet'), ('qemu', False, 'has no disk yet')):
            with self.subTest(name), self.assertRaisesRegex(database.Missing, words):
                place.take(name, windows, self.folder)

    def checkouts(self):
        """A checkout and a worktree of it: their folders for the disk."""
        main, tree = (os.path.join(self.folder, name) for name in ('main one', 'tree'))
        for words in (['init', '-q', main], ['-C', main, '-c', 'user.name=a', '-c', 'user.email=b',
                                             'commit', '-q', '--allow-empty', '-m', 'it'],
                      ['-C', main, 'worktree', 'add', '-q', '--detach', tree]):
            subprocess.run(['git', *words], check=True, capture_output=True)
        self.tree, self.main = tree, main
        return [os.path.join(each, 'build/databases-machine') for each in (tree, main)]

    def disk(self, folder):
        os.makedirs(folder, exist_ok=True)
        pathlib.Path(folder, 'databases.vhdx').touch()

    def taken(self, root):
        """The folder that a run of the checkout `root` starts the machine from."""
        seen = []

        def machine_of(_, folder):
            seen.append(folder)
            raise database.Missing('no machine here')
        with (mock.patch.object(place, 'machine_of', machine_of),
              mock.patch.object(place, 'folders', lambda real=place.folders: real(root)),
              contextlib.redirect_stderr(io.StringIO()),
              self.assertRaises(database.Missing) as why):
            place.take('vtr-databases', True)
        return seen[0] if seen else str(why.exception)

    def test_a_worktree_takes_its_own_disk_and_else_that_of_the_main_checkout(self):
        own, main = self.checkouts()
        self.disk(main)
        self.assertEqual(self.taken(self.tree), main)
        os.makedirs(own)
        self.assertEqual(self.taken(self.tree), main)
        gone = os.path.join(own, 'databases.vhdx')
        os.symlink(os.path.join(self.folder, 'removed'), gone)  # into a worktree that was removed
        self.assertEqual(self.taken(self.tree), main)
        os.remove(gone)
        self.disk(own)
        self.assertEqual(self.taken(self.tree), own)
        self.assertEqual(self.taken(self.main), main)

    def test_without_a_disk_the_places_that_were_looked_at_are_named(self):
        own, main = self.checkouts()
        self.assertEqual(
            self.taken(self.tree),
            "the databases' machine has no disk yet, not in %s and not in %s:"
            " benchmarks/suite/machine/make_disk.py --folder '%s' makes it, for all worktrees" % (
                own, main, main))
        self.disk(own)  # a worktree's is not the main checkout's
        self.assertEqual(
            self.taken(self.main), "the databases' machine has no disk yet, not in %s:"
            " benchmarks/suite/machine/make_disk.py --folder '%s' makes it" % (main, main))
        shutil.rmtree(os.path.join(self.main, '.git'))  # a copy without its history
        self.assertEqual(self.taken(self.main).count('not in'), 1)

    def test_the_relay_is_built_in_this_checkout_wherever_the_disk_is(self):
        built = []
        self.enterContext(mock.patch.object(in_hyperv.relay, 'build', built.append))
        self.enterContext(mock.patch.object(
            in_hyperv.hv_run, 'started', mock.Mock(side_effect=in_hyperv.hv_run.Busy('in use'))))
        with self.assertRaises(database.Missing):
            in_hyperv.Machine(self.folder)
        self.assertEqual(built, [pathlib.Path(place.ROOT, 'build/databases-relay')])

    def test_without_a_name_nothing_is_started(self):
        place.take(None, False, self.folder)
        self.assertIsNone(place.of())
        # Servers on Windows need one, which may be there: a program above took it.
        with self.assertRaisesRegex(database.Missing, '--databases vtr-test or vtr-databases'):
            place.take(None, True, self.folder)
        its = self.note()
        place.take(None, True, self.folder)
        self.assertEqual(place.of().note, its.note)

    def test_the_machine_ends_with_the_program_and_what_that_started_uses_it(self):
        pathlib.Path(self.folder, 'databases.vhdx').touch()
        said = subprocess.run([sys.executable, '-c', PROGRAM, self.folder], text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
                              env={**os.environ, 'PYTHONPATH': MACHINE})
        self.assertEqual(said.stdout.splitlines(), [
            'started vtr-databases', 'at 172.20.0.7 with Linux 6.8', 'ended with a fault'],
            said.stderr)

    def test_a_machine_that_another_program_has_is_told_with_since_when(self):
        pathlib.Path(self.folder, 'databases.vhdx').touch()
        hv_run = in_hyperv.hv_run
        self.enterContext(mock.patch.multiple(hv_run, LOCKS=self.folder, PATIENCE_S=0))
        self.enterContext(mock.patch.object(in_hyperv.relay, 'build', lambda _: 'relay'))
        with (hv_run.hold('vtr-test'), contextlib.redirect_stderr(io.StringIO()),
              self.assertRaisesRegex(database.Missing, r'^vtr-test is in use since \d\d:\d\d \(')):
            place.take('vtr-test', True, self.folder)

    def test_nobody_waits_there_for_the_databases_in_wsl(self):
        self.enterContext(mock.patch.dict(os.environ, VTR_BENCH='/bench/check-tokio'))
        self.assertEqual(database.run_folder(), '/bench/check-tokio/run')
        self.note()
        self.assertEqual(database.run_folder(), os.path.join(self.folder, 'run-check-tokio'))

    def note(self, **more):
        """As take() leaves one."""
        name = os.path.join(self.folder, 'place.json')
        with open(name, 'w', encoding='utf-8') as f:
            json.dump({'title': 'in QEMU', 'cores': 2, 'memory': 2048, 'kernel': '6.8',
                       'address': '10.0.2.15', 'at': '127.0.0.1', 'ports': [[1, 2], [3, 4]],
                       'data': '/dev/vdb', 'console': os.path.join(self.folder, 'console'),
                       **more}, f)
        os.environ[place.NOTE] = name
        return place.Place(json.loads(pathlib.Path(name).read_text(encoding='utf-8')))

    def test_each_program_has_ports_of_its_own_and_keeps_them(self):
        one, two, three = self.note(), self.note(), self.note()
        self.assertEqual((one.free_pair(), two.free_pair(), one.free_pair()),
                         ([1, 2], [3, 4], [1, 2]))
        with self.assertRaisesRegex(database.Missing, 'room for 2 sets'):
            three.free_pair()
        for each in (one, two):
            each.lock.close()

    def test_the_page_says_where_the_databases_were(self):
        its = self.note(title='vtr-databases on Hyper-V')
        for words in ('vtr-databases on Hyper-V', '2 processors', '2048 MB', 'Linux 6.8',
                      'files were on a disk'):
            self.assertIn(words, its.text())
        self.assertEqual(its.settings(), {'title': 'vtr-databases on Hyper-V', 'cores': 2,
                                          'memory': 2048, 'kernel': '6.8', 'files': 'on a disk'})
        self.assertIn('files were in its memory', self.note(data='memory').text())

    def test_the_machines_own_words_say_what_it_did(self):
        its = self.note()
        self.assertEqual(its.why_it_ended(), '')
        console = pathlib.Path(self.folder, 'console')
        for said, why in (
                ('databases: address 10.0.2.15\r\n', ''),
                ('databases: ended: nobody came\r\n', 'turned itself off: nobody came'),
                ('[ 9.1] Out of memory: Killed process 88 (postgres) total-vm:9kB\r\n'
                 'databases: ended: nobody came\r\n',
                 'had no more room: Out of memory: Killed process 88 (postgres)')):
            console.write_text(said, encoding='utf-8')
            with self.subTest(said):
                self.assertEqual(its.why_it_ended(), why)

    def test_without_a_disk_the_machine_has_more_memory_and_one_set(self):
        pathlib.Path(self.folder, 'databases.vhdx').touch()
        made = []

        class OnHyperV(Machine):
            def __init__(self, folder, cores, memory, seconds, machine):
                made.append((cores, memory, seconds, machine))
                super().__init__(self.data, folder)
        self.enterContext(mock.patch.object(in_hyperv, 'Machine', OnHyperV))
        self.enterContext(mock.patch.object(place.atexit, 'register'))
        self.enterContext(contextlib.redirect_stderr(io.StringIO()))
        for name, data, sets in (('vtr-test', 'memory', 1), ('vtr-databases', '/dev/sdb', 2)):
            OnHyperV.data = data  # and the memory is what the machine says, not what was asked
            place.take(name, True, self.folder)
            note = json.loads(pathlib.Path(os.environ[place.NOTE]).read_text(encoding='utf-8'))
            self.assertEqual((note['sets'], note['data'], note['kernel']), (sets, data, '6.8.0-9'))
            self.assertEqual((note['cores'], note['memory']), (3, 3072))
        self.assertEqual(made, [(2, 4096, 3600, 'vtr-test'), (2, 2048, 43200, 'vtr-databases')])

    def test_a_note_whose_program_has_ended_is_told(self):
        os.environ[place.NOTE] = os.path.join(self.folder, 'gone')
        with self.assertRaisesRegex(database.Missing, 'gone with the program'):
            place.of()

    def test_words_of_the_option(self):
        import argparse  # noqa: PLC0415
        parser = argparse.ArgumentParser()
        place.add_option(parser)
        self.assertIsNone(parser.parse_args([]).databases)
        self.assertEqual(parser.parse_args(['--databases', 'qemu']).databases, 'qemu')
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            parser.parse_args(['--databases', 'mine'])


class InTheSuite(unittest.TestCase):
    def setUp(self):
        self.its = place.Place({'title': 'vtr-databases on Hyper-V', 'cores': 2, 'memory': 2048,
                                'kernel': '6.8', 'at': 'a', 'address': 'a', 'ports': None,
                                'data': '/dev/sdb', 'sets': 2})
        self.enterContext(mock.patch.object(place, 'of', lambda: self.its))

    def test_no_measured_start_begins_before_a_look_at_the_machines_network(self):
        self.its.way = network(OWN + 'qdisc netem 5f: dev eth0 parent 5e:4 delay 400ms\n')
        for kind in (suite.Measured, suite.AsMachine):
            shop = kind.__new__(kind)
            shop.data = mock.Mock()
            with self.subTest(kind.__name__), self.assertRaisesRegex(database.Missing, 'netem'):
                shop.start()
            shop.data.start.assert_not_called()

    def test_a_folder_has_one_place_of_the_databases(self):
        folder = self.enterContext(tempfile.TemporaryDirectory(prefix='place-test-'))
        kept, name = suite.Suite.__new__(suite.Suite), suite.MACHINE_OF_DATABASES
        kept.folder, kept.servers = folder, []
        for was in ({}, {name: self.its.settings()}):
            for now in ({}, {name: self.its.settings()}):
                with self.subTest(was=was, now=now):
                    suite.keep_json(kept.path('suite.json'), {'format': 2, **was})
                    kept.settings = lambda now=now: {'format': 2, **now}
                    self.assertEqual(kept.whole(), was == now)

    def test_no_more_servers_at_once_than_the_machine_has_room_for(self):
        self.assertEqual(suite_check.at_once([1, 2, 3]), 2)
        self.assertEqual(suite_check.at_once([1]), 1)
        self.its.note['sets'] = 1
        self.assertEqual(suite_check.at_once([1, 2, 3]), 1)
        self.its = None
        self.assertEqual(suite_check.at_once([1, 2, 3]), 3)


class Machine:
    """One that has started, with its data on `data`."""

    def __init__(self, data, folder):
        self.data, self.way = data, mock.Mock(key='', host_key='', way=[])
        self.way.path = lambda name: os.path.join(folder, name)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def control(self):
        return self.way

    def console(self):
        return ('databases: kernel 6.8.0-9, 3 cores, 2901 MiB, data on %s\n'
                'databases: address 172.20.0.7\n' % self.data)

    def console_file(self):
        return ''


# Takes a machine that is none, starts a program that looks for it, and ends by a fault.
PROGRAM = '''
import os, subprocess, sys, tempfile
import place

class Way:
    key, host_key, way = 'key', 'host key', ['-p', '7']
    folder = tempfile.mkdtemp(dir=sys.argv[1])
    def path(self, name):
        return os.path.join(self.folder, name)

class Machine:
    def __init__(self, *_):
        pass
    def __enter__(self):
        return self
    def __exit__(self, *_):
        print('ended with a fault', flush=True)
    def control(self):
        return Way()
    def console(self):
        return ('databases: kernel 6.8, 2 cores, 9 MiB, data on memory' + chr(10) +
                'databases: address 172.20.0.7' + chr(10))
    def console_file(self):
        return ''

def machine_of(name, folder):
    print('started', name, flush=True)
    return Machine(), None
place.machine_of = machine_of
place.take('vtr-databases', True, sys.argv[1])
subprocess.run([sys.executable, '-c', """
import place
its = place.of()
print('at', its.at, 'with Linux', its.note['kernel'])
"""], check=True)
raise RuntimeError
'''


if __name__ == '__main__':
    unittest.main()
