#!/usr/bin/env python3
"""The load tool as a person starts it with --http3, on the system's own sockets, against the
server of stub_http3.hpp (http3_server.cpp). The exact figures are those of load_http3_test.

Usage: load_http3_program_test.py LOAD HTTP3_SERVER
"""
import re
import signal
import subprocess
import threading
import unittest

from running import PROGRAMS, alone, bound_work, main, ms, number, server


def load(told, *args):
    """The tool's run by HTTP/3 at the server that printed `told`, as running.load."""
    port, fingerprint = told
    words = [PROGRAMS['load'], 'https://localhost:%d/' % port, '--http3', '--trust=' + fingerprint,
             '--threads=1', '--runs=1', '--seconds=1', '--warm-up=0', *args]
    return subprocess.run(words, capture_output=True, text=True, timeout=30, check=False)


class Http3(unittest.TestCase):
    def test_the_time_is_the_servers(self):
        with server(20000) as told:
            done = load(told, '--connections=8')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('\nHTTP/3 by TLS 1.3 with TLS_AES_128_GCM_SHA256 and X25519, 8 connections',
                      done.stdout)
        self.assertGreaterEqual(ms(done.stdout, 'P50'), 19.8)  # less the stub's 0.2 of a road
        self.assertLess(ms(done.stdout, 'P50'), 40)
        self.assertLessEqual(number(done.stdout, 'requests a second'), 8 * 51)
        self.assertGreater(number(done.stdout, 'requests a second'), 2 * 50)
        self.assertNotIn('requests (', done.stdout)  # none went wrong

    def test_the_server_is_found_by_its_udp_port(self):
        with server(1000) as told:
            done = load(told, '--connections=8')
        self.assertRegex(done.stdout, re.compile(r"^server's CPU +[0-9.]+ %$", re.M))
        self.assertNotIn('for the server got lost is not known', done.stdout)

    def test_what_the_server_has_no_room_for_is_told_as_its_side(self):
        # It stands still for a second of the measured time, and 200 connections ask again.
        with subprocess.Popen([PROGRAMS['server'], '1000', '200'], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True) as stub:
            stopped = [threading.Timer(1.5, stub.send_signal, [signal.SIGSTOP]),
                       threading.Timer(2.5, stub.send_signal, [signal.SIGCONT])]
            try:
                port, fingerprint = stub.stdout.readline().split()
                for each in stopped:
                    each.start()
                done = load((int(port), fingerprint), '--connections=200', '--seconds=4')
            finally:
                for each in stopped:
                    each.cancel()
                stub.kill()
        self.assertRegex(done.stdout,
                         r'\n[0-9,]+ datagrams that came for the server found no more room')

    def test_a_server_without_room_is_told_by_its_own_word(self):
        with server(1000, 3) as told:
            done = load(told, '--connections=8')
        self.assertRegex(done.stdout, r'[0-9]+ times the server did not take a connection\. Why, '
                                      r'the last time: CONNECTION_REFUSED\.\n')

    def test_the_work_for_a_request(self):
        bound_work(self, 14000, 5, server,
                   lambda told: load(told, '--connections=8', '--at-once=8'))


if __name__ == '__main__':
    alone()
    main()
