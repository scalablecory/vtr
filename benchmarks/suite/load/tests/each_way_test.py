#!/usr/bin/env python3
"""../../each_way.py between a client and a memcached that are made up: which two connections belong
together, that every byte passes, how much it holds, and that each end is the end of all.

Usage: each_way_test.py
"""
import os
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../..'))
import database  # noqa: E402

SECONDS = 10


def read(line, size):
    """So many bytes, or fewer when the other side ends."""
    out = bytearray()
    while len(out) < size and (piece := line.recv(min(size - len(out), 1 << 20))):
        out += piece
    return bytes(out)


def ended(line):
    try:
        return line.recv(1) == b''
    except ConnectionResetError:
        return True


def reset(line):
    line.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    line.close()


class Test(unittest.TestCase):
    def setUp(self):
        self.memcached = socket.create_server(('127.0.0.1', 0))
        self.memcached.settimeout(SECONDS)
        self.addCleanup(self.memcached.close)
        self.port = database.free_port()
        self.program = subprocess.Popen(
            [sys.executable, os.path.join(HERE, '../../each_way.py'), str(self.port),
             str(self.memcached.getsockname()[1])],
            preexec_fn=database.ends_with_us(9), stdin=subprocess.DEVNULL)
        self.addCleanup(self.program.wait)
        self.addCleanup(self.program.kill)
        until = time.monotonic() + SECONDS
        while not database.Databases.listens(self.port):
            self.assertLess(time.monotonic(), until)
            time.sleep(0.02)

    def call(self, word):
        line = socket.create_connection(('127.0.0.1', self.port), SECONDS)
        self.addCleanup(line.close)
        line.sendall(word)
        return line

    def there(self):
        line, _ = self.memcached.accept()
        line.settimeout(SECONDS)
        self.addCleanup(line.close)
        return line

    def three(self, word=b'12345678'):
        """The questions' connection, the answers', and memcached's."""
        asks, hears = self.call(b'Q' + word), self.call(b'A' + word)
        self.assertEqual(read(hears, 1), b'K')
        return asks, hears, self.there()

    def works(self):
        """Whatever a case did, others are served, and nothing computes for nobody."""
        asks, hears, there = self.three(b'the next')
        asks.sendall(b'question')
        self.assertEqual(read(there, 8), b'question')
        there.sendall(b'answer')
        self.assertEqual(read(hears, 6), b'answer')
        before = self.computed()
        time.sleep(0.5)
        self.assertLess(self.computed() - before, 0.2)

    def computed(self):
        with open('/proc/%d/stat' % self.program.pid, encoding='ascii') as f:
            words = f.read().rpartition(')')[2].split()
        return (int(words[11]) + int(words[12])) / os.sysconf('SC_CLK_TCK')

    def test_two_that_belong_together_find_each_other_in_any_order(self):
        words = [b'%8d' % i for i in range(20)]
        lines = {}
        for way, order in ((b'Q', words), (b'A', words[::-1])):
            for i, word in enumerate(order):
                if (i % 2 == 0) == (way == b'Q'):
                    lines[way + word] = self.call(way + word)
        for way in (b'A', b'Q'):
            for word in words:
                if way + word not in lines:
                    lines[way + word] = self.call(way + word)
        for word in words:
            self.assertEqual(read(lines[b'A' + word], 1), b'K')
            lines[b'Q' + word].sendall(word)
        for _ in words:
            there = self.there()
            word = read(there, 8)
            there.sendall(word[::-1])
            self.assertEqual(read(lines[b'A' + word], 8), word[::-1])
        self.works()

    def test_a_word_that_comes_in_pieces_is_one(self):
        asks, hears = self.call(b'Q123'), self.call(b'A')
        time.sleep(0.1)
        hears.sendall(b'1234567')
        time.sleep(0.1)
        asks.sendall(b'45678')
        hears.sendall(b'8')
        self.assertEqual(read(hears, 1), b'K')
        self.there()
        self.works()

    def test_much_goes_both_ways_at_once_and_every_byte_arrives(self):
        asks, hears, there = self.three()
        questions, answers = os.urandom(20 << 20), os.urandom(30 << 20)
        came = {}
        work = [threading.Thread(target=run, daemon=True) for run in (
            lambda: asks.sendall(questions), lambda: there.sendall(answers),
            lambda: came.update(questions=read(there, len(questions))),
            lambda: came.update(answers=read(hears, len(answers))))]
        for each in work:
            each.start()
        for each in work:
            each.join(SECONDS)
        self.assertTrue(came == {'questions': questions, 'answers': answers})

    def test_it_takes_no_more_than_it_can_pass_on(self):
        asks, _, there = self.three()
        asks.settimeout(0.5)
        sent = 0
        with self.assertRaises(TimeoutError):
            while sent < 200 << 20:
                sent += asks.send(bytes(1 << 20))
        # The rest is in the system's buffers. And it answers others meanwhile.
        with open('/proc/%d/statm' % self.program.pid, encoding='ascii') as f:
            self.assertLess(int(f.read().split()[1]) * os.sysconf('SC_PAGE_SIZE'), 60 << 20)
        self.works()
        self.assertEqual(len(read(there, sent)), sent)

    def test_answers_go_on_after_the_end_of_the_questions(self):
        asks, hears, there = self.three()
        asks.sendall(b'the last question')
        asks.shutdown(socket.SHUT_WR)
        self.assertEqual(read(there, 100), b'the last question')
        there.sendall(b'the last answer')
        there.close()
        self.assertEqual(read(hears, 100), b'the last answer')
        self.assertTrue(ended(asks))
        self.works()

    def test_the_end_of_one_is_the_end_of_all(self):
        for which in range(3):
            for end in (reset, socket.socket.close) if which else (reset,):
                lines = self.three()
                end(lines[which])
                for i, each in enumerate(lines):
                    if i != which:
                        self.assertTrue(ended(each), (which, i, end))
        self.works()

    def test_a_half_whose_other_one_never_comes_harms_nobody(self):
        for way, other in ((b'Q', b'A'), (b'A', b'Q')):
            self.call(way + b'12345678').close()
            time.sleep(0.2)
            # The one that is gone is not taken for this one's.
            late = self.call(other + b'12345678')
            late.settimeout(0.3)
            with self.assertRaises(TimeoutError):
                late.recv(1)
            late.close()
        for wrong in (b'X12345678', b'Q12345678 and more', b'get key\r\n'):
            self.assertTrue(ended(self.call(wrong)), wrong)
        self.call(b'Q').close()
        time.sleep(0.2)
        self.works()

    def test_without_memcached_both_end(self):
        port = self.memcached.getsockname()[1]
        self.memcached.close()
        asks, hears = self.call(b'Q12345678'), self.call(b'A12345678')
        self.assertTrue(ended(hears))
        self.assertTrue(ended(asks))
        self.memcached = socket.create_server(('127.0.0.1', port))
        self.memcached.settimeout(SECONDS)
        self.addCleanup(self.memcached.close)
        self.works()


if __name__ == '__main__':
    unittest.main()
