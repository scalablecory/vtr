"""How conformance.py asks a server of the shop: one request over each version of HTTP, and a relay
that holds back what a database answers.

The client is curl with nghttp2, ngtcp2 and nghttp3, which shares no code with any of the servers.
It is curl-8.24.0/curl in the suite's folder (database.py), or the program that VTR_BENCH_CURL
names. Without it the system's curl asks what it can, and that is hardly ever HTTP/3.
"""
import contextlib
import glob
import http.client
import io
import json
import os
import queue
import re
import shutil
import socket
import subprocess
import threading
import time

import database
import trips

SECONDS = 20  # for one answer, when a neighbor of the server is away too
STOPPED = 10  # so many a server may stand still while its round trips are counted

# How curl is told, which of the server's ports it asks, and what it has to have spoken.
WAYS = {
    'http1': ('--http1.1', 'http', 'port', 'HTTP/1.1'),
    'https': ('--http1.1', 'https', 'safe_port', 'HTTP/1.1'),
    'h2c': ('--http2-prior-knowledge', 'http', 'clear_port', 'HTTP/2'),
    'h2': ('--http2', 'https', 'safe_port', 'HTTP/2'),
    'h3': ('--http3-only', 'https', 'safe_port', 'HTTP/3'),
}


class NoAnswer(Exception):
    pass


class Answer:
    def __init__(self, status, head, body):
        self.status, self.head, self.body = status, head, body

    def json(self):
        return json.loads(self.body)


def curl():
    named = os.environ.get('VTR_BENCH_CURL')
    if named:
        return named
    own = os.path.join(database.folder(), 'curl-8.24.0/curl')
    return own if os.path.exists(own) else shutil.which('curl')


def can(way):
    """Whether this curl speaks it."""
    if curl() is None:
        return False
    said = subprocess.run([curl(), '-q', '--version'], capture_output=True, text=True, check=True)
    features = re.search(r'^Features:(.*)$', said.stdout, re.M)[1].split()
    return {'HTTP/1.1': 'SSL', 'HTTP/2': 'HTTP2', 'HTTP/3': 'HTTP3'}[WAYS[way][3]] in features


def ask(way, shop, method, path, head, body):
    """One request on a connection of its own."""
    told, scheme, port, version = WAYS[way]
    # A field without a value is written "name;": "name:" would leave it out.
    fields = ['%s: %s' % field if field[1] else field[0] + ';' for field in head.items()]
    command = [curl(), '-q', '-sS', '-i', told, '--noproxy', '*', '--max-time', str(SECONDS),
               '--cacert', shop.certificate, '--path-as-is', '--globoff', '--request', method]
    if scheme == 'https':  # the contract's
        command += ['--tls13-ciphers', 'TLS_AES_128_GCM_SHA256', '--curves', 'X25519']
    for field in fields:
        command += ['-H', field]
    if body is not None:
        command += ['--data-binary', '@-']
    done = subprocess.run(
        [*command, '%s://127.0.0.1:%d%s' % (scheme, getattr(shop, port), path)],
        input=body or b'', capture_output=True, check=False, timeout=2 * SECONDS)
    if done.returncode != 0:
        raise NoAnswer('curl %s: %s' % (told, done.stderr.decode().strip()))
    reply = io.BytesIO(done.stdout)
    status = 100
    while status == 100:  # curl asks before it sends a large body
        spoken, status = reply.readline().split()[:2]
        if spoken.decode() != version:
            raise NoAnswer('%s was spoken, not %s' % (spoken.decode(), version))
        status, head = int(status), http.client.parse_headers(reply)
    return Answer(status, head, reply.read())


def is_busy(pid):
    """Whether a thread of it does not sleep: it computes, waits for a processor or is stopped."""
    for stat in glob.glob('/proc/%d/task/*/stat' % pid):
        with contextlib.suppress(OSError), open(stat, encoding='utf-8', errors='replace') as file:
            if file.read().rpartition(')')[2].split()[0] not in 'SI':
                return True
    return False


class Relay:
    """Between a server and one of its databases. What that sends while `held` is not 0 arrives that
    many seconds later: what a server asks without waiting for it has then been asked before.
    `noted` is all that the server sent, `trips` what counts just now how often it waited. With
    databases in a machine of their own, wire.Wire has its place.

    Never under load: with 100 requests at once these threads kept some answers of memcached for
    more than a second, which the server then no longer waited for."""

    def __init__(self, target, host='127.0.0.1'):
        """`target` is the database's port; at `host` the server finds the relay."""
        self.target, self.held, self.noted = target, 0, bytearray()
        self.order, self.trips = threading.Lock(), None
        self.pid = None  # the server's, where it is a program of this Linux
        self.servers = {}  # each connection, and whether it has sent nothing yet
        self.listener = socket.create_server((host, 0), backlog=1024)
        self.port = self.listener.getsockname()[1]
        self.start(self.accept)

    @staticmethod
    def start(work, *args):
        threading.Thread(target=work, args=args, daemon=True).start()

    def accept(self):
        with contextlib.suppress(OSError):  # closed
            while True:
                server, _ = self.listener.accept()
                try:
                    line = socket.create_connection(('127.0.0.1', self.target), 5)
                except OSError:
                    server.close()
                    continue
                line.settimeout(None)
                for end in (server, line):
                    end.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                answers = queue.SimpleQueue()
                self.start(self.ask_on, server, line)
                self.start(self.take, line, answers)
                self.start(self.answer, answers, server, line)

    def ask_on(self, server, line):
        with self.order:
            self.servers[server] = True
            if self.trips:
                self.trips.opened(server)
        with contextlib.suppress(OSError):
            while server.recv(1, socket.MSG_PEEK):
                with self.order:
                    piece = server.recv(65536)
                    self.servers[server] = False
                    self.noted += piece
                    if self.trips:
                        self.trips.asked(server, piece)
                line.sendall(piece)
        with self.order:
            del self.servers[server]
        with contextlib.suppress(OSError):
            line.shutdown(socket.SHUT_RDWR)

    def take(self, line, answers):
        """Two pieces of one answer are both late by the same time, not one after the other."""
        with contextlib.suppress(OSError):
            while piece := line.recv(65536):
                answers.put((time.monotonic() + self.held, piece))
        answers.put(None)

    def answer(self, answers, server, line):
        while (next_one := answers.get()) is not None:
            due, piece = next_one
            time.sleep(max(0, due - time.monotonic()))
            with contextlib.suppress(OSError):
                while self.trips and piece:
                    piece = self.in_order(server, piece, time.monotonic() < due + STOPPED)
                server.sendall(piece)
        with contextlib.suppress(OSError):
            server.shutdown(socket.SHUT_RDWR)
        line.close()

    @staticmethod
    def has_more(server):
        try:
            return bool(server.recv(1, socket.MSG_PEEK | socket.MSG_DONTWAIT))
        except OSError:
            return False

    def in_order(self, server, piece, patient):
        """Hands on what the server takes at once, unless it has sent something that nobody here
        has read yet: that was not asked after this answer. While `patient` it also waits until the
        server does: one that is stopped may be about to send more. Gives what is left."""
        with self.order:
            if (self.trips and not (patient and self.pid and is_busy(self.pid)) and
                    not any(map(self.has_more, self.servers))):
                try:
                    size = server.send(piece, socket.MSG_DONTWAIT)
                except BlockingIOError:
                    size = 0
                self.trips.went(server, piece[:size])
                self.trips.arrived(server)
                piece = piece[size:]
        if piece:
            time.sleep(0.001)
        return piece

    @property
    def unseen(self):
        return None if self.pid else trips.UNSEEN

    @contextlib.contextmanager
    def holding(self, seconds):
        self.held = seconds
        try:
            yield
        finally:
            self.held = 0

    @contextlib.contextmanager
    def noting(self):
        """Gives a bytearray, which has all that the server sent meanwhile once this has ended."""
        begun, sent = len(self.noted), bytearray()
        yield sent
        sent += self.noted[begun:]

    @contextlib.contextmanager
    def counting(self, across=True):
        """Gives the Trips of what is asked meanwhile, whole once this has ended."""
        with self.order:
            its = self.trips = trips.Trips(across)
            for server in [server for server, silent in self.servers.items() if silent]:
                its.opened(server)
        try:
            yield its
        finally:
            with self.order:
                self.trips = None

    def close(self):
        with contextlib.suppress(OSError):
            self.listener.shutdown(socket.SHUT_RDWR)
        self.listener.close()


def statements(log):
    """Each statement that a log of PostgreSQL has, in its order: the session, how it was sent, and
    its text on one line."""
    for session, how, sql in re.findall(
            r'^([^|\n]+)\|LOG:  (execute [^:]+|statement): ((?:.*\n)(?:\t.*\n)*)', log, re.M):
        yield session, how, ' '.join(sql.replace(';', ' ').split())
