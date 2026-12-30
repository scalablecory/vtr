"""vtr's shop as a machine of its own, asked from Windows (suite_check.py --hyperv).

The shop's image needs no operating system. On Hyper-V, tools/hyperv/hv_run.py starts it. Windows
reaches that machine, and WSL does not; the machine reaches neither PostgreSQL nor memcached, which
stay in WSL. So beside.exe joins connections to both (servers/beside/Joiner.cs), with each_way.py
in front of memcached, and the load tool runs on Windows too.

The machine says itself how much it computes; how much memory it uses cannot be seen from outside.
And Windows puts its processors where it likes: hv_run.py has no way to bind them.
"""
import contextlib
import glob
import os
import random
import re
import signal
import socket
import subprocess
import sys
import threading
import time

import beside
import database

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IMAGE = 'build/kvm-x86_64/vtr/shop/shop_hyperv.img'
WINDOWS = '/mnt/c'  # a program of Windows wants a folder that Windows has
RUNNER = '/mnt/c/Program Files/vtr-hyperv'
MEMORY = 4096  # MB, the most that hv_run.py gives; 10,000 connections of HTTP/2 take 2,500
PLACED = ('Hyper-V chooses the processors of its machine: no number of it is to be compared. The '
          'machine is an image without an operating system, as vtr builds one: it knows at each '
          "moment which coroutine runs, which vtr's programs for Linux and Windows leave out, and "
          'has HTTP/3 on one processor alone. What it says to memcached passes two programs of the '
          'suite, and the processor time of the one in WSL counts to the databases.')
LONGEST = 1800  # seconds; then Hyper-V ends the machine, whatever became of this program
START, END = 90, 30  # seconds; the image itself waits 60 for an address, and says that it has none
ADDRESS = re.compile(r'^address (\S+) at \d+ ms', re.M)  # once all its ports listen
FAILED = re.compile(r'^shop: (?!ended)(.*)', re.M)
ENDED = 'shop: ended'
# A machine of several cores has a port for each, where the connections of that core wait, one after
# the other from --parked on. The shop takes no port below this one for that, nor more than 8 cores.
FIRST_PARKED = 49152
NAMES = ('--listen', '--listen-h2c', '--listen-tls', '--parked')


def parked(cores):
    """How many connections wait at each core, by the joiner's letter: PostgreSQL's, memcached's."""
    return {'p': -(-100 // cores), 'm': 2}


def ports_in_a_row(count):
    """The first of so many that nobody has now. Linux gives a connection none from 61000 on."""
    while True:
        first = random.randrange(61000, 65537 - count)
        with contextlib.suppress(OSError), contextlib.ExitStack() as held:
            for port in range(first, first + count):
                held.enter_context(socket.socket()).bind(('127.0.0.1', port))
            return first


def said_in(name):
    """Its lines end with one character, whatever the machine ended them with."""
    with open(name, encoding='utf-8', errors='replace') as f:
        return f.read()


class HyperV:
    """A start of the image on Hyper-V. `command` begins with what hv_run.py is started by."""
    ports = (80, 8080, 443, FIRST_PARKED)  # in the order of NAMES

    def take(self, cores):
        self.cores = cores

    def __init__(self, image, command=None, runner=RUNNER):
        self.image, self.runner = image, runner
        self.command = command or [sys.executable, os.path.join(ROOT, 'tools/hyperv/hv_run.py')]

    def start(self, words, files, log):
        """`files` are the options whose value is a file; the machine has no files, so their texts
        go into the image. That is a copy, which lies in memory and in the folders of hv_run.py's
        run, and goes with it: it holds the key and the secrets."""
        sys.path[:0] = [os.path.join(ROOT, 'tools/image-builder'),
                        os.path.join(ROOT, 'benchmarks/suite/servers/vtr')]
        import image  # noqa: PLC0415 - only a start here needs both
        import mkvhdx  # noqa: PLC0415
        words = list(words)
        for i, word in enumerate(words):
            if word in files:
                with open(words[i + 1], encoding='ascii') as f:
                    words[i + 1] = f.read()
        with open(os.path.join(ROOT, self.image), 'rb') as f:
            esp = image.written_into(f.read(), words)
        disk = os.memfd_create('disk')
        self.earlier = set(self.runs('*'))  # one of them can have had our process's number
        try:
            with open(disk, 'wb', closefd=False) as f:
                f.write(mkvhdx.fixed_vhdx(mkvhdx.gpt_disk(esp)))
            self.process = subprocess.Popen(
                [*self.command, '/proc/self/fd/%d' % disk, '--network', '--memory', str(MEMORY),
                 '--cores', str(self.cores), '--seconds', str(LONGEST), '--until', ENDED],
                stdin=subprocess.DEVNULL, stdout=log, stderr=log, pass_fds=[disk],
                # Not ended with us by a signal: it deletes the copy of the image. The joiner's
                # end ends the machine, and so hv_run.py too.
                start_new_session=True)
        finally:
            os.close(disk)

    def runs(self, number):
        """The consoles of the runs that hv_run.py made in a process of this number."""
        return glob.glob(os.path.join(glob.escape(self.runner), 'out', 'r*-%s' % number,
                                      'console.txt'))

    def console(self):
        """All that the machine said."""
        for name in set(self.runs(self.process.pid)) - self.earlier:
            return said_in(name)
        return ''

    def host(self):
        """Where Windows finds it: the last address that it had."""
        return ADDRESS.findall(self.console())[-1]

    def give_up(self):
        """After END seconds. Nothing but its own word or its time ends a machine there."""
        return 'the machine did not end when it was told to; Hyper-V ends it %d minutes after ' \
               'its start' % (LONGEST // 60)


class Here:
    """The same by a program in WSL that takes the shop's words, at ports of 127.0.0.1: image.py,
    which starts QEMU, or a test's."""

    def __init__(self, command):
        self.command = command

    def take(self, cores):
        """On one core it is started as before there were more."""
        self.cores = ['--cores', str(cores)] if cores > 1 else []
        self.ports = (*(database.free_port() for _ in NAMES[1:]), ports_in_a_row(cores))

    def start(self, words, _, log):
        self.log = log.name
        self.process = subprocess.Popen(
            [*self.command, *self.cores, *words], stdin=subprocess.DEVNULL, stdout=log, stderr=log,
            preexec_fn=database.ends_with_us(signal.SIGTERM))

    def console(self):
        return said_in(self.log)

    @staticmethod
    def host():
        return '127.0.0.1'

    def give_up(self):
        self.process.kill()
        return 'the machine did not end when it was told to, and was killed'


class Machine:
    """A machine that runs, with the program that joins it to the databases: what the suite asks of
    beside.Server. `stores` are the databases, with each_way.py before memcached, `files` their
    certificate and key. It gets a core for each of the `processors`, on which the joiner runs."""

    def __init__(self, start, stores, files, settings, processors, log):
        self.machine, self.log, self.joiner = start, log, None
        start.take(len(processors))
        # The image's address comes when its port of UDP listens too. WSL's relay has TCP alone.
        self.http3 = isinstance(start, HyperV)
        # New for each start: whoever knows them gets a connection to the databases.
        secrets = os.urandom(64).hex()
        words = [text for name, port in zip(NAMES, start.ports)
                 for text in (name, ('127.0.0.1:%d' if isinstance(start, Here) else '0.0.0.0:%d') %
                              port)]
        options = [text for pair in files.items() for text in pair]
        start.start([*words, '--parked-secrets', secrets, *options, *settings], files, log)
        try:
            self.wait_for(lambda: ADDRESS.search(start.console()), 'an address')
            self.join(secrets, stores, processors)
        except BaseException:
            self.kill()
            self.wait()
            raise

    def wait_for(self, there, what):
        """Raises database.Missing when the machine ends first or does not get there."""
        until = time.monotonic() + START
        while not there():
            why = FAILED.search(self.machine.console())
            if why or self.machine.process.poll() is not None:
                raise database.Missing('the machine ended: %s; its output is in %s' % (
                    why.group(1).strip() if why else 'it did not say why', self.log.name))
            if time.monotonic() > until:
                raise database.Missing('the machine has not said %s in %d s; its output is in %s' %
                                       (what, START, self.log.name))
            time.sleep(0.1)

    def join(self, secrets, stores, processors):
        places = ['%s:%d:127.0.0.1:%s' % (kind, count, port) for (kind, count), port in zip(
            parked(len(processors)).items(), (stores.postgres, '%d/each-way' % stores.each_way))]
        first = self.machine.ports[-1]
        self.joiner = subprocess.Popen(
            [beside.of_ours(), 'join', beside.mask(processors),
             '%s:%d-%d' % (self.machine.host(), first, first + len(processors) - 1), *places],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, cwd=WINDOWS)
        self.joiner.stdin.write(secrets.encode() + b'\n')
        self.joiner.stdin.flush()
        said = []
        threading.Thread(target=lambda: said.append(self.joiner.stdout.readline()),
                         daemon=True).start()
        self.wait_for(lambda: said, 'that connections may wait there')
        if not said[0]:
            raise database.Missing('beside.exe could not join the machine to the databases: ' +
                                   self.last_words())

    def last_words(self):
        return (said_in(self.log.name).strip().splitlines() or ['it said nothing'])[-1]

    def address(self, name):
        """HOST:PORT on Windows of what an option of NAMES opened."""
        return '%s:%d' % (self.machine.host(), self.machine.ports[NAMES.index(name)])

    def poll(self):
        """None while it runs and has its databases."""
        ended = self.machine.process.poll()
        return ended if ended is not None or self.joiner is None else self.joiner.poll()

    @staticmethod
    def strays():
        """Nobody can bind it, so nothing has left what it was given."""
        return 0

    def kill(self):
        """The end of the joiner's input tells the machine to end."""
        if self.joiner:
            self.joiner.stdin.close()
            try:
                self.joiner.wait(END)
            except subprocess.TimeoutExpired:
                self.joiner.kill()
            self.joiner.stdout.close()
        elif isinstance(self.machine, Here):
            self.machine.process.terminate()

    def wait(self):
        """A machine that nobody told to end does so after a minute without connections."""
        told = self.joiner is not None and self.joiner.returncode == 0
        try:
            self.machine.process.wait(END if told else START + END)
        except subprocess.TimeoutExpired:
            print('suite: ' + self.machine.give_up(), file=sys.stderr)
