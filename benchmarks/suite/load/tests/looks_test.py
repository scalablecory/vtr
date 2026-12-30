#!/usr/bin/env python3
"""../../looks.py beside a program that listens, computes and has a child: whether it says what
they computed, where they may run, and that one has ended.

Usage: looks_test.py
"""
import os
import signal
import socket
import subprocess
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
LOOKS = os.path.join(HERE, '../../looks.py')
# Listens at a port, says it and its child's number, and lets the child compute until told. Then
# the child ends, and it says so.
SERVER = '''
import os, signal, socket, time
listens = socket.create_server(('127.0.0.1', 0))
child = os.fork()
if child == 0:
    while True:
        pass
print(listens.getsockname()[1], child, flush=True)
input()
os.kill(child, signal.SIGTERM)
os.waitid(os.P_PID, child, os.WEXITED | os.WNOWAIT)
print('killed', flush=True)
input()
os.wait()
print('ended', flush=True)
input()
'''


def start(*command):
    return subprocess.Popen([sys.executable, *command], stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, text=True)


def tell(program):
    """A line's end, which both programs wait for."""
    program.stdin.write('\n')
    program.stdin.flush()


class Test(unittest.TestCase):
    def setUp(self):
        self.server = self.started('-c', SERVER)
        port, child = self.server.stdout.readline().split()
        self.port, self.child, self.ended = port, int(child), False
        self.addCleanup(self.end_child)

    def end_child(self):
        """It would compute for ever: nobody else ends it when its parent is killed."""
        if not self.ended:
            os.kill(self.child, signal.SIGKILL)

    def started(self, *command):
        out = start(*command)
        self.addCleanup(out.stdout.close)
        self.addCleanup(out.wait)
        self.addCleanup(out.stdin.close)
        self.addCleanup(out.kill)
        return out

    def look(self, looks):
        """The time, the numbers of each process and of each thread, and the last word."""
        tell(looks)
        at, processes, threads = 0, {}, {}
        while (words := looks.stdout.readline().split()) and len(words) > 1:
            if words[0] == 'at':
                at = int(words[1])
            elif words[0] == 'process':
                processes[int(words[1])] = list(map(int, words[2:]))
            else:
                threads[int(words[1])] = [*map(int, words[2:5]), words[5]]
        return at, processes, threads, *words

    def test_the_childs_work_is_told_while_it_runs_and_after_its_end(self):
        looks = self.started(LOOKS, self.port)
        self.assertEqual(looks.stdout.readline(), 'ready\n')
        first, before, _, said = self.look(looks)
        self.assertEqual(said, 'end')
        self.assertEqual(set(before), {self.server.pid, self.child})
        time.sleep(0.5)
        second, after, threads, _ = self.look(looks)
        self.assertTrue(0 < after[self.child][0] - before[self.child][0]
                        <= (second - first) * 1.05, (before, after))
        self.assertGreater(after[self.child][0], after[self.server.pid][0])
        process, ran, _, where = threads[self.child]
        self.assertEqual(process, self.child)
        self.assertLess(abs(ran - after[self.child][0]), 200_000_000)
        self.assertEqual(where, ','.join(map(str, sorted(os.sched_getaffinity(self.child)))))
        _, _, memory, _, files = after[self.server.pid]
        self.assertGreater(memory, 1_000_000)
        self.assertGreaterEqual(files, 4)  # its three streams, and the socket

        # The system still has it, and shows its files to nobody. Its work is not its parent's yet.
        tell(self.server)
        self.assertEqual(self.server.stdout.readline(), 'killed\n')
        self.ended = True
        _, between, _, said = self.look(looks)
        self.assertEqual(said, 'end')
        self.assertGreaterEqual(between[self.child][0], after[self.child][0])
        self.assertEqual(between[self.child][2:], [0, 0, 0])

        tell(self.server)
        self.assertEqual(self.server.stdout.readline(), 'ended\n')
        _, last, _, _ = self.look(looks)
        self.assertEqual(set(last), {self.server.pid})
        self.assertGreaterEqual(last[self.server.pid][1], after[self.child][0] - 20_000_000)

        tell(self.server)
        self.server.wait()
        self.assertEqual(self.look(looks)[-1], 'gone')

    def test_a_port_without_a_program_is_told(self):
        with socket.socket() as free:
            free.bind(('127.0.0.1', 0))
            looks = self.started(LOOKS, self.port, str(free.getsockname()[1]))
            self.assertEqual(looks.stdout.read(), '')
            self.assertEqual(looks.wait(), 1)


if __name__ == '__main__':
    unittest.main()
