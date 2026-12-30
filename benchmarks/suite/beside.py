"""A server of the shop that runs on Windows, for conformance.py and suite.py in WSL.

It listens on 127.0.0.1 of Windows, which WSL cannot reach, and no port is opened for it. So
servers/beside/Beside.cs starts it there and carries every connection over its own standard input
and output; here they are ports of 127.0.0.1 again. The other way needs nothing: Windows' programs
reach what listens on WSL's own address, as the databases do then (database.open_to_windows).

That is for what a server answers, never for how fast: a measured one is asked on Windows itself,
at its own ports (Server.there), by the load tool that run() starts there.
"""
import contextlib
import functools
import os
import queue
import socket
import struct
import subprocess
import sys
import threading

import asking
import database

HEAD = struct.Struct('<IcI')  # of a frame: the connection, what it is, how many bytes follow
LARGEST = 65536
OURS = '/vtr-suite/'  # the folder of servers/build.py on Windows
# Whether the programs there run at Windows' normal priority. Low, they don't disturb who uses the
# computer, but may get no processor for some 100 ms: so a measured load, whose longest answers
# are judged, sets this for its server and its load tool (plan/adhoc/phase-12r-details.md).
at_normal_priority = False  # pylint: disable=invalid-name


def path(name):
    """As Windows has it."""
    return subprocess.run(['wslpath', '-w', name], capture_output=True, text=True,
                          check=True).stdout.strip()


def for_the_user_alone(name):
    """An empty file on Windows' disk that nobody else can read, whatever its folder says."""
    with open(name, 'wb'):
        pass
    system = '/mnt/c/Windows/System32/'

    def ask(program, *args):
        return subprocess.run([system + program, *args], stdin=subprocess.DEVNULL, cwd='/mnt/c',
                              capture_output=True, check=True).stdout
    # Its number, which is written in the same letters whatever the user's name is.
    user = ask('whoami.exe', '/user', '/fo', 'csv', '/nh').split(b'"')[-2].decode()
    ask('icacls.exe', path(name), '/inheritance:r', '/grant:r', '*%s:F' % user)


def starter(program):
    """beside.exe of the checkout that built the program, whose folder is the first in OURS. For a
    program of vtr's own build, which is not there, that of this checkout. That one is made anew
    before anything runs from it: Windows replaces no program that runs."""
    ours = of_ours()
    before, there, after = program.partition(OURS)
    return os.path.join(before + OURS, after.split('/')[0],
                        'beside/publish/beside/release_win-x64/beside.exe') if there else ours


@functools.cache
def of_ours():
    """Made anew when its sources have changed."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'servers'))
    import build  # noqa: PLC0415 - it asks Windows where its folders are
    return build.beside()


def allowed(processors):
    """What beside.exe is told of them, by their numbers, and of the priority."""
    return (str(sum(1 << each for each in processors))
            + (':normal' if at_normal_priority else ''))


def run(program, args, processors, **options):
    """Runs a program there to its end, on these processors, with `options` of subprocess.run."""
    # Its input stays open for as long as it may run, and ends with this process.
    ours, theirs = os.pipe()
    try:
        return subprocess.run(
            [starter(program), 'run', allowed(processors), path(program), *args], stdin=ours,
            cwd='/mnt/c', check=False,
            # For what it asks of database.py, here in WSL again.
            env={**os.environ, 'WSLENV': 'VTR_BENCH:' + database.NOTE}, **options)
    finally:
        os.close(ours)
        os.close(theirs)


class Server:
    """What conformance.py needs of subprocess.Popen, and the server's ports. `ports` are ours for
    {http}, {clear} and {safe} in its arguments; the last has a UDP port too. `environment` is
    more for its own. `processors` are Windows' numbers; None: as many as this program has. Raises
    OSError, before it starts anything, when another program has one of `ports`."""

    def __init__(self, command, ports, log, environment, processors=None):
        self.ports, self.returncode = ports, None
        self.lock, self.lines, self.last = threading.Lock(), {}, 0
        # `http3` is None until every other port of the server is there.
        self.answers, self.ended, self.http3 = queue.SimpleQueue(), threading.Event(), None
        program, *args = command
        beside = starter(program)
        self.listeners = self.take(ports)  # they listen once those of Windows are there
        # Which ones of Windows' this program has nobody here knows.
        given = processors or range(len(os.sched_getaffinity(0)))
        self.beside = subprocess.Popen(
            [beside, 'serve', allowed(given), path(program), *args],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, cwd='/mnt/c',
            # Windows gets those alone that WSLENV names.
            env={**os.environ, **environment, 'WSLENV': ':'.join(environment)})
        asking.Relay.start(self.read)

    def poll(self):
        return self.returncode if self.ended.is_set() else None

    def wait(self, seconds=None):
        if not self.ended.wait(seconds):
            raise subprocess.TimeoutExpired('the server on Windows', seconds)
        return self.returncode

    def kill(self):
        """Ends the server and the program beside it, which gives it some seconds."""
        for listener in self.listeners:
            with contextlib.suppress(OSError):
                listener.shutdown(socket.SHUT_RDWR)
            listener.close()
        with self.lock, contextlib.suppress(OSError):
            self.beside.stdin.close()
        self.beside.wait(20)
        self.ended.set()

    def send_signal(self, _):
        """Ctrl+Break, by which Windows tells a program of the console to end."""
        self.send(0, b'K')

    def computed(self):
        """The cycles of the server so far."""
        return self.ask(b'C', '<Q')

    def strays(self):
        """How many of its threads may run on processors that it was not given."""
        return self.ask(b'O', '<i')

    def waiting(self, port):
        """How many of 1000 connections wait there while the server is stopped."""
        return self.ask(b'W', '<i', bytes([self.ports.index(port)]))

    def there(self):
        """The server's own ports on Windows, in the order of `ports`, and its number there."""
        *ports, number = self.ask_all(b'P', '<4i')
        return ports, number

    def ask(self, kind, form, body=b''):
        return self.ask_all(kind, form, body)[0]

    def ask_all(self, kind, form, body=b''):
        self.send(0, kind, body)
        return struct.unpack(form, self.answers.get(timeout=asking.SECONDS))

    def send(self, number, kind, body=b''):
        with self.lock:
            with contextlib.suppress(OSError, ValueError):  # it has ended
                self.beside.stdin.write(HEAD.pack(number, kind, len(body)) + body)
                self.beside.stdin.flush()

    def read(self):
        """The frames from Windows, to their end."""
        frames = self.beside.stdout
        while len(head := frames.read(HEAD.size)) == HEAD.size:
            number, kind, length = HEAD.unpack(head)
            body = frames.read(length)
            if kind in b'DE' and number in self.lines:
                self.lines[number].put(body if kind == b'D' else None)
            elif kind in b'COPW':
                self.answers.put(body)
            elif kind == b'L':
                self.listen()
                self.http3 = body == b'\1'
            elif kind == b'X':
                self.returncode, = struct.unpack('<i', body)
                self.ended.set()
        self.ended.set()

    @staticmethod
    def take(ports):
        """A socket for each, and at the end the one for the datagrams of the last."""
        taken = []
        for port, kind in (*((port, socket.SOCK_STREAM) for port in ports),
                           (ports[-1], socket.SOCK_DGRAM)):
            taken.append(socket.socket(type=kind))
            try:
                if kind == socket.SOCK_STREAM:  # an earlier server's connections may linger
                    taken[-1].setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                taken[-1].bind(('127.0.0.1', port))
            except OSError as why:
                for each in taken:
                    each.close()
                raise OSError(why.errno, 'port %d of 127.0.0.1 in WSL, which stands for one of the'
                              ' server on Windows: %s' % (port, why.strerror)) from why
        return taken

    def listen(self):
        *listeners, datagrams = self.listeners
        for place, listener in enumerate(listeners):
            listener.listen(1024)
            asking.Relay.start(self.accept, listener, place)
        asking.Relay.start(self.carry_datagrams, datagrams)

    def heard(self):
        """What beside.exe has said so far of the server's ports, for who waits in vain."""
        if self.http3:
            return 'all its ports were there'
        try:
            ports = self.there()[0]
        except (queue.Empty, struct.error):
            return 'beside.exe does not answer'
        if self.http3 is False:
            return ('nobody had UDP port %d of 127.0.0.1 of Windows, 2 s after its TCP ports were'
                    ' there' % ports[-1])
        return ('beside.exe has not found all of its TCP ports so far (127.0.0.1 of Windows, ports'
                ' %d, %d and %d)' % tuple(ports))

    def line(self, carry, *args):
        """A new connection's number; what Windows answers on it goes to `carry`."""
        with self.lock:
            self.last += 1
            number = self.last
        answers = self.lines[number] = queue.SimpleQueue()
        asking.Relay.start(carry, answers, *args)
        return number

    def accept(self, listener, place):
        with contextlib.suppress(OSError):  # closed
            while True:
                client, _ = listener.accept()
                client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                number = self.line(self.answer, client)
                self.send(number, b'T', bytes([place]))
                asking.Relay.start(self.carry, client, number)

    def carry(self, client, number):
        with contextlib.suppress(OSError):
            while piece := client.recv(LARGEST):
                self.send(number, b'D', piece)
        self.send(number, b'E')

    @staticmethod
    def answer(answers, client):
        while (piece := answers.get()) is not None:
            with contextlib.suppress(OSError):  # it has gone, which carry() sees too
                client.sendall(piece)
        with contextlib.suppress(OSError):
            client.shutdown(socket.SHUT_RDWR)
        client.close()

    def carry_datagrams(self, datagrams):
        numbers = {}
        with contextlib.suppress(OSError):  # closed
            while True:
                piece, client = datagrams.recvfrom(LARGEST)
                kind = b'D'
                if client not in numbers:
                    numbers[client] = self.line(self.answer_datagrams, datagrams, client)
                    kind = b'U'
                self.send(numbers[client], kind, piece)

    @staticmethod
    def answer_datagrams(answers, datagrams, client):
        while (piece := answers.get()) is not None:
            with contextlib.suppress(OSError):
                datagrams.sendto(piece, client)
