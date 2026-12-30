#!/usr/bin/env python3
"""Tries `beside.exe join` (Joiner.cs) from WSL, with a machine and a database that are made up
here. Started by hand, since it needs Windows: join_test.py [unittest's words]

Windows reaches both on 127.0.0.1 of WSL. The program that carries that puts the ends of a
connection a little later than one computer would, so each wait here has room."""
import concurrent.futures
import contextlib
import os
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..'))
import beside  # noqa: E402
import database  # noqa: E402
import on_hyperv  # noqa: E402

OURS, THEIRS = os.urandom(32), os.urandom(32)
SECONDS = 10


def listener():
    made = socket.create_server(('127.0.0.1', 0), backlog=128)
    made.settimeout(SECONDS)
    return made


def port_of(listening):
    return listening.getsockname()[1]


def read(connection, size):
    """So many bytes, or fewer when the other side ends."""
    out = b''
    while len(out) < size and (piece := connection.recv(size - len(out))):
        out += piece
    return out


def ended(connection):
    try:
        return connection.recv(1) == b''
    except ConnectionResetError:
        return True


def reset(connection):
    connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    connection.close()


class Join(unittest.TestCase):
    def setUp(self):
        self.machine, self.database, self.waiting = listener(), listener(), []
        self.addCleanup(self.machine.close)
        self.addCleanup(self.database.close)

    def start(self, *kinds, secrets=OURS + THEIRS, machine=None):
        words = [each if '127' in each else '%s:127.0.0.1:%d' % (each, port_of(self.database))
                 for each in kinds]
        self.joiner = subprocess.Popen(
            [beside.of_ours(), 'join', '5', machine or '127.0.0.1:%d' % port_of(self.machine),
             *words],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, cwd='/mnt/c')
        self.addCleanup(self.stop)
        self.joiner.stdin.write(secrets.hex().encode() + b'\n')
        self.joiner.stdin.flush()

    def stop(self):
        self.joiner.stdin.close()
        self.joiner.wait(SECONDS)
        self.joiner.stdout.close()

    def parked(self):
        """The next connection that waits at the machine, and the letter of its kind."""
        connection, _ = self.machine.accept()
        connection.settimeout(SECONDS)
        self.addCleanup(connection.close)
        self.waiting.append(connection)
        said = read(connection, 33)
        self.assertEqual(said[:32], OURS)
        return connection, said[32:]

    def called(self):
        connection, _ = self.database.accept()
        connection.settimeout(SECONDS)
        self.addCleanup(connection.close)
        return connection

    def joined(self):
        """(the machine's end of a connection, the database's)."""
        taken, _ = self.parked()
        taken.sendall(THEIRS)
        there = self.called()
        self.assertEqual(read(taken, 1), b'K')
        return taken, there

    def nobody_calls(self, listening, seconds):
        listening.settimeout(seconds)
        try:
            with self.assertRaises(TimeoutError):
                listening.accept()
        finally:
            listening.settimeout(SECONDS)

    def test_as_many_as_were_asked_wait_and_no_database_is_called(self):
        self.start('p:5', 'm:2')
        letters = sorted(self.parked()[1] for _ in range(7))
        self.assertEqual(letters, [b'm'] * 2 + [b'p'] * 5)
        self.assertIn(b'all are parked', self.joiner.stdout.readline())
        self.nobody_calls(self.machine, 2)
        self.nobody_calls(self.database, 0.1)

    def test_each_core_of_the_machine_has_its_own_that_wait_and_one_letter_ends_all(self):
        first = on_hyperv.ports_in_a_row(3)
        cores = [socket.create_server(('127.0.0.1', first + i), backlog=128) for i in range(3)]
        for each in cores:
            each.settimeout(SECONDS)
            self.addCleanup(each.close)
        self.start('p:2', 'm:1', machine='127.0.0.1:%d-%d' % (first, first + 2))
        for self.machine in cores:
            self.assertEqual(sorted(self.parked()[1] for _ in range(3)), [b'm', b'p', b'p'])
        self.assertIn(b'all are parked', self.joiner.stdout.readline())
        # What the last one took is parked there again, and not at another.
        reset(self.waiting[-1])
        self.assertIn(self.parked()[1], (b'm', b'p'))
        self.joiner.stdin.close()
        self.machine = cores[0]
        self.assertEqual(self.parked()[1], b'e')
        for each in cores:
            self.nobody_calls(each, 0.5)

    def test_each_kind_goes_to_its_own_database(self):
        other = listener()
        self.addCleanup(other.close)
        first = self.database
        self.start('p:1', 'm:1:127.0.0.1:%d' % port_of(other))
        for _ in range(2):
            taken, letter = self.parked()
            taken.sendall(THEIRS)
            self.database = first if letter == b'p' else other
            self.called().sendall(letter)
            self.assertEqual(read(taken, 2), b'K' + letter)

    def test_bytes_go_both_ways_and_the_next_one_waits_already(self):
        self.start('p:1')
        taken, there = self.joined()
        self.parked()  # while the first one is in use
        much = os.urandom(3 << 20)
        for way in ((taken, there), (there, taken)):
            for at in range(0, len(much), 1 << 16):
                way[0].sendall(much[at:at + (1 << 16)])
                self.assertTrue(read(way[1], 1 << 16) == much[at:at + (1 << 16)])

    def each_way(self):
        """each_way.py before the database; how the joiner is told of it."""
        port = database.free_port()
        program = subprocess.Popen(
            [sys.executable, os.path.join(HERE, '../../each_way.py'), str(port),
             str(port_of(self.database))], stdin=subprocess.DEVNULL)
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        until = time.monotonic() + SECONDS
        while not database.Databases.listens(port) and time.monotonic() < until:
            time.sleep(0.02)
        return '127.0.0.1:%d/each-way' % port, program

    def test_each_way_has_its_own_connection_when_it_is_told_so(self):
        place, program = self.each_way()
        self.start('p:1', 'm:1:' + place)
        for _ in range(2):  # PostgreSQL's have one, as ever
            taken, letter = self.parked()
            taken.sendall(THEIRS)
            there = self.called()
            self.assertEqual(read(taken, 1), b'K')
            if letter == b'm':
                break
        # Not both ways at once: this machine is in WSL too, and has one connection for both.
        much = os.urandom(3 << 20)
        for at in range(0, len(much), 1 << 16):
            for one, other in ((taken, there), (there, taken)):
                one.sendall(much[at:at + (1 << 16)])
                self.assertTrue(read(other, 1 << 16) == much[at:at + (1 << 16)])
        # Each end is passed on, by whichever side and way it comes.
        reset(there)
        self.assertTrue(ended(taken))
        taken, there = self.joined()
        reset(taken)
        self.assertTrue(ended(there))
        taken, there = self.joined()
        program.kill()
        self.assertTrue(ended(taken))
        self.assertTrue(ended(there))

    def test_each_way_without_the_database_is_an_end(self):
        place, _ = self.each_way()
        self.start('m:1:' + place)
        self.database.close()
        taken, _ = self.parked()
        taken.sendall(THEIRS)
        self.assertEqual(read(taken, 100), b'')  # no 'K': it knows

    def test_the_last_bytes_before_an_end_arrive(self):
        # Not what comes back after an end: through WSL's way from Windows to here nothing did.
        self.start('p:1')
        taken, there = self.joined()
        taken.sendall(b'the last word')
        taken.shutdown(socket.SHUT_WR)
        self.assertEqual(read(there, 100), b'the last word')
        taken, there = self.joined()
        there.sendall(b'the last answer')
        there.shutdown(socket.SHUT_WR)
        self.assertEqual(read(taken, 100), b'the last answer')

    def test_when_one_side_is_gone_the_other_is_told(self):
        self.start('p:1')
        taken, there = self.joined()
        reset(there)
        self.assertTrue(ended(taken))
        taken, there = self.joined()
        reset(taken)
        self.assertTrue(ended(there))

    def test_who_does_not_know_the_second_secret_gets_no_database(self):
        self.start('p:1')
        for wrong in (os.urandom(32), OURS, THEIRS[:31] + bytes([THEIRS[31] ^ 1])):
            stranger, _ = self.parked()
            stranger.sendall(wrong)
            self.assertTrue(ended(stranger))
        self.nobody_calls(self.database, 1)
        self.joined()  # and the right one gets it afterwards

    def test_a_machine_that_speaks_too_early_or_goes_gets_no_database(self):
        self.start('p:1')
        taken, _ = self.parked()
        taken.sendall(THEIRS + b'and more')
        self.assertIn(read(taken, 100), (b'', b'K'))
        taken, _ = self.parked()
        reset(taken)
        self.joined()

    def test_a_database_that_is_not_there_is_an_end(self):
        # With or without the 'K': for a while Windows still takes calls for a port that WSL has
        # closed, and ends them.
        self.start('p:1')
        self.database.close()
        began = time.monotonic()
        for _ in range(3):
            taken, _ = self.parked()
            taken.sendall(THEIRS)
            self.assertIn(read(taken, 100), (b'', b'K'))
        self.assertLess(time.monotonic() - began, 3 * 5 + 5)

    def test_a_machine_that_starts_later_or_again_is_found(self):
        self.start('p:2')
        port = port_of(self.machine)
        self.machine.close()
        time.sleep(3)
        self.machine = socket.create_server(('127.0.0.1', port), backlog=128)
        self.machine.settimeout(SECONDS)
        waiting = [self.parked()[0] for _ in range(2)]
        for each in waiting:
            reset(each)
        for _ in range(2):
            self.parked()

    def test_a_machine_that_always_closes_is_not_called_all_the_time(self):
        self.start('p:1')
        calls, until = 0, time.monotonic() + 5
        while time.monotonic() < until:
            connection, _ = self.machine.accept()
            reset(connection)
            calls += 1
        self.assertGreater(calls, 3)
        self.assertLess(calls, 12)  # after 0.1, 0.2, 0.4, 0.8 s and then each second

    def test_a_dead_database_does_not_make_it_call_all_the_time(self):
        self.start('p:100')
        self.database.close()
        self.bound_calls()

    def test_a_database_that_ends_each_call_does_not_either(self):
        # As Windows does it for a while for a port that WSL has closed.
        self.start('p:100')

        def end_each():
            with contextlib.suppress(OSError):
                while True:
                    self.database.accept()[0].close()
        threading.Thread(target=end_each, daemon=True).start()
        self.bound_calls()

    def test_a_machine_that_always_speaks_too_early_does_not_either(self):
        self.start('p:100')
        self.database.close()  # so that its bytes are there before the database
        self.bound_calls(THEIRS + b'and more')

    def bound_calls(self, word=THEIRS):
        """The machine takes each connection as soon as it comes, whatever became of the last."""
        calls, until = [], time.monotonic() + 5

        def take():
            while time.monotonic() < until and len(calls) < MANY:
                with contextlib.suppress(OSError):
                    connection, _ = self.machine.accept()
                    self.addCleanup(connection.close)
                    connection.settimeout(SECONDS)
                    read(connection, 33)
                    connection.sendall(word)
                    calls.append(1)
        MANY = 3000
        self.machine.settimeout(0.5)
        with concurrent.futures.ThreadPoolExecutor(16) as together:
            for _ in range(16):
                together.submit(take)
        print('%d connections in %.1f s without an answer of the database' % (
            len(calls), time.monotonic() - until + 5))
        self.assertGreater(len(calls), 100)
        self.assertLess(len(calls), 1000)  # each of the 100 after 0.1, 0.2, 0.4, 0.8 s, then 1 s

    def test_the_end_of_its_input_ends_the_machine(self):
        self.start('p:1')
        taken, there = self.joined()
        self.assertEqual(self.parked()[1], b'p')
        self.nobody_calls(self.machine, 1)
        self.joiner.stdin.close()
        last, letter = self.parked()
        self.assertEqual(letter, b'e')
        self.assertEqual(last.recv(1), b'')  # no reset, which could overtake the letter
        self.assertTrue(ended(taken))
        self.assertTrue(ended(there))
        self.assertEqual(self.joiner.wait(SECONDS), 0)

    def test_when_it_is_killed_each_connection_ends(self):
        # The machine ends by itself when it has none of ours for some seconds.
        self.start('p:3')
        taken, there = self.joined()
        waiting = [self.parked()[0] for _ in range(3)]
        number = self.joiner.stdout.readline().split()[-1].decode()
        subprocess.run(['/mnt/c/Windows/System32/taskkill.exe', '/F', '/PID', number], check=True,
                       cwd='/mnt/c', stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        began = time.monotonic()
        for each in (taken, there, *waiting):
            self.assertTrue(ended(each))
        self.assertLess(time.monotonic() - began, 2)
        self.nobody_calls(self.machine, 1)

    def test_wrong_words_are_refused(self):
        def status(machine, kind, secrets=OURS + THEIRS):
            done = subprocess.run([beside.of_ours(), 'join', '5', machine, kind], cwd='/mnt/c',
                                  input=secrets.hex().encode() + b'\n', check=False,
                                  capture_output=True)
            self.assertNotIn(OURS.hex().encode()[:8], (done.stdout + done.stderr).lower())
            return done.returncode
        good = 'p:1:127.0.0.1:1'
        self.assertEqual(status('127.0.0.1:1', good), 0)
        # To port 0 no system sends anything, so nobody is called when the check is broken.
        for machine in ('172.32.0.1:0', '192.0.2.1:0', '[::1]:0', 'shop:0', '192.0.2.1:0-1',
                        '127.0.0.1:9-8', '127.0.0.1:1-65', '127.0.0.1:65535-65536', '127.0.0.1:1-',
                        '127.0.0.1:1-2-3'):
            self.assertEqual(status(machine, good), 2, machine)
        for kind in ('p:1:172.16.0.1:1', 'p:0:127.0.0.1:1', 'pp:1:127.0.0.1:1', 'p',
                     'e:1:127.0.0.1:1'):
            self.assertEqual(status('127.0.0.1:1', kind), 2, kind)
        for secrets in (OURS, OURS + THEIRS + b'\0', b''):
            self.assertEqual(status('127.0.0.1:1', good, secrets), 2)


class Way(unittest.TestCase):
    """Which addresses it calls (Switch.cs), for adapters that are made up."""
    SWITCH = 'vEthernet (Default Switch)='
    OFFICE = 'Ethernet=172.20.0.9/16'  # of the same private range

    def way(self, machine, *adapters):
        """(our address on the way to the machine, or why there is none; the exit status)."""
        done = subprocess.run([beside.of_ours(), 'way', '5', machine, *adapters], cwd='/mnt/c',
                              stdin=subprocess.DEVNULL, capture_output=True, check=False)
        self.assertEqual(done.stderr, b'')
        return done.stdout.decode().strip(), done.returncode

    def test_only_an_address_in_the_switchs_own_network(self):
        there = self.OFFICE, self.SWITCH + '172.23.64.1/20'
        for machine in ('172.23.64.2', '172.23.70.9', '172.23.79.254'):
            self.assertEqual(self.way(machine, *there), ('172.23.64.1', 0))
        # The network's own, Windows' own, the one for all, the nearest outside, the office's.
        for machine in ('172.23.64.0', '172.23.64.1', '172.23.79.255', '172.23.63.255',
                        '172.23.80.0', '172.20.0.10'):
            said, status = self.way(machine, *there)
            self.assertEqual(status, 2, machine)
            self.assertIn('is no machine', said)

    def test_without_the_switch_nobody_is_called(self):
        for others in ((), (self.OFFICE,), ('vEthernet (WSL)=172.20.0.1/20',)):
            said, status = self.way('172.20.0.10', *others)
            self.assertEqual(status, 2)
            self.assertIn('no adapter "vEthernet (Default Switch)"', said)


class Through(unittest.TestCase):
    def test_a_program_on_windows_gets_the_database_behind_each_port(self):
        with listener() as first, listener() as second:
            words = ['127.0.0.1:%d' % port_of(each) for each in (first, second)]
            with subprocess.Popen([beside.of_ours(), 'through', '5', *words], cwd='/mnt/c',
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE) as through:
                ports = through.stdout.readline().split()
                self.assertEqual(len(ports), 2)
                for database, port in zip((first, second), ports):
                    # curl says something at once, before anybody has answered.
                    with subprocess.Popen(
                            ['/mnt/c/Windows/System32/curl.exe', '-q', '-s', '--noproxy', '*',
                             '--max-time', '10', 'http://127.0.0.1:' + port.decode()],
                            cwd='/mnt/c', stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE) as client:
                        connection, _ = database.accept()
                        with connection:
                            connection.settimeout(SECONDS)
                            self.assertEqual(read(connection, 6), b'GET / ')
                            connection.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n'
                                               b'here')
                            self.assertEqual(client.stdout.read(), b'here')
                through.stdin.close()
                self.assertEqual(through.wait(SECONDS), 0)

    def test_it_leads_nowhere_but_to_this_computer(self):
        done = subprocess.run([beside.of_ours(), 'through', '5', '192.0.2.1:80'], cwd='/mnt/c',
                              stdin=subprocess.DEVNULL, capture_output=True, check=False)
        self.assertEqual(done.returncode, 2)


if __name__ == '__main__':
    unittest.main()
