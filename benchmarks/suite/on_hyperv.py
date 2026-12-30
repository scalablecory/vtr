"""vtr's shop as a machine of its own, asked from Windows (suite_check.py --hyperv).

The shop's image needs no operating system. On Hyper-V, tools/hyperv/hv_run.py starts it. Windows
reaches that machine, and WSL does not, so the load tool runs on Windows too. The machine calls
PostgreSQL and memcached in WSL itself, at WSL's own address and at DATABASES: Windows has to pass
on what goes from its one network to the other, and WSL's firewall has to let those two ports in
(README.md of load/, "vtr's shop on Hyper-V"). With --databases both are in another machine beside
it, at that one's address, and nothing of this is needed.

The machine says itself how much it computes; how much memory it uses cannot be seen from outside.
And Windows puts its processors where it likes: hv_run.py has no way to bind them.
"""
import contextlib
import glob
import os
import re
import signal
import socket
import subprocess
import sys
import time

import database

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.append(os.path.join(ROOT, 'tools/hyperv'))
import hv_run  # noqa: E402

IMAGE = 'build/kvm-x86_64/vtr/shop/shop_hyperv.img'
WINDOWS = '/mnt/c'  # a program of Windows wants a folder that Windows has
CURL = '/mnt/c/Windows/System32/curl.exe'  # Windows' own
RUNNER = '/mnt/c/Program Files/vtr-hyperv'
MEMORY = 4096  # MB, the most that hv_run.py gives; 10,000 connections of HTTP/2 take 2,500
# PostgreSQL's and memcached's ports for a machine there. A rule of WSL's firewall names them.
DATABASES = 25432, 21211
PLACED = ('Hyper-V chooses the processors of its machine: no number of it is to be compared. The '
          'machine is an image without an operating system, as vtr builds one: it knows at each '
          "moment which coroutine runs, which vtr's programs for Linux and Windows leave out.")
IN_WSL = ('It calls the databases in WSL itself, over a network that Windows makes between the '
          'two.')
LONGEST = 1800  # seconds; then Hyper-V ends the machine, whatever became of this program
START, END = 90, 30  # seconds; the image itself waits 60 for an address, and says that it has none
ADDRESS = re.compile(r'^address (\S+) at \d+ ms', re.M)  # once all its ports listen
FAILED = re.compile(r'^shop: (?!ended)(.*)', re.M)
ENDED = 'shop: ended'
# The last is where a connection ends the machine: nobody can send it a signal.
NAMES = ('--listen', '--listen-h2c', '--listen-tls', '--end-at')


class InUse(database.Missing):
    """Another run has the machine, so no other start of it would come further now."""


def said_in(name):
    """Its lines end with one character, whatever the machine ended them with."""
    with open(name, encoding='utf-8', errors='replace') as f:
        return f.read()


class HyperV:
    """A start of the image on Hyper-V. `command` begins with what hv_run.py is started by."""
    ports = (80, 8080, 443, 9000)  # in the order of NAMES
    listens = '0.0.0.0'
    http3 = True

    def __init__(self, image, command=None, runner=RUNNER):
        self.image, self.runner = image, runner
        self.command = command or [sys.executable, os.path.join(ROOT, 'tools/hyperv/hv_run.py')]

    @staticmethod
    def open(databases):
        """Before the databases start: they are to be where the machine calls them."""
        databases.open_to_windows(DATABASES)

    def start(self, words, files, cores, log):
        """`files` are the options whose value is a file; the machine has no files, so their texts
        go into the image. That is a copy, which lies in memory and in the folders of hv_run.py's
        run, and goes with it: it holds the key."""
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
            self.process = hv_run.started(
                [*self.command, '/proc/self/fd/%d' % disk, '--network', '--memory', str(MEMORY),
                 '--cores', str(cores), '--seconds', str(LONGEST), '--until', ENDED],
                'vtr-test', patience=0,
                stdin=subprocess.DEVNULL, stdout=log, stderr=log, pass_fds=[disk],
                # Not ended with us by a signal: it deletes the copy of the image, once the machine
                # has ended.
                start_new_session=True)
        except hv_run.Busy as why:
            raise InUse(str(why)) from why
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

    def leave(self):
        """Before it has an address. One that never began never begins: its hv_run.py ends, and
        takes the image away. One that runs ends by itself after a minute without an address."""
        if not hv_run.began(self.runner, self.process.pid, self.earlier):
            self.process.terminate()

    def host(self):
        """Where Windows finds it: the last address that it had."""
        return ADDRESS.findall(self.console())[-1]

    def end(self):
        """A connection from Windows, whatever becomes of the request on it."""
        subprocess.run([CURL, '--silent', '--noproxy', '*', '--max-time', '5',
                        'http://%s:%d/' % (self.host(), self.ports[-1])], cwd=WINDOWS, check=False,
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)

    def give_up(self):
        """After END seconds. Nothing but such a connection or its time ends a machine there."""
        return 'the machine did not end when it was told to; Hyper-V ends it %d minutes after ' \
               'its start' % (LONGEST // 60)


class Here:
    """The same by a program in WSL that takes the shop's words, at ports of 127.0.0.1: image.py,
    which starts QEMU, or a test's."""
    listens = '127.0.0.1'
    http3 = False  # Windows reaches ports of WSL by TCP alone

    def __init__(self, command):
        self.command = command
        self.ports = [database.free_port() for _ in NAMES]

    @staticmethod
    def open(databases):
        """They are at 127.0.0.1, where the program finds them."""

    def start(self, words, _, cores, log):
        """On one core it is started as before there were more."""
        self.log = log.name
        cores = ['--cores', str(cores)] if cores > 1 else []
        self.process = subprocess.Popen(
            [*self.command, *cores, *words], stdin=subprocess.DEVNULL, stdout=log, stderr=log,
            preexec_fn=database.ends_with_us(signal.SIGTERM))

    def console(self):
        return said_in(self.log)

    def leave(self):
        self.process.terminate()

    @staticmethod
    def host():
        return '127.0.0.1'

    def end(self):
        with (contextlib.suppress(OSError),
              socket.create_connection((self.host(), self.ports[-1]), 5) as line):
            line.recv(1)  # until the machine has closed it

    def give_up(self):
        self.process.kill()
        return 'the machine did not end when it was told to, and was killed'


class Machine:
    """A machine that runs: what the suite asks of beside.Server. `files` are its certificate and
    its key, `settings` more words for the shop, the databases' places among them."""

    def __init__(self, start, files, settings, cores, log):
        self.machine, self.log, self.http3 = start, log, start.http3
        self.told = False
        words = [text for name, port in zip(NAMES, start.ports)
                 for text in (name, '%s:%d' % (start.listens, port))]
        start.start([*words, *(text for pair in files.items() for text in pair), *settings], files,
                    cores, log)
        try:
            self.wait_for_address()
        except BaseException:
            self.kill()
            self.wait()
            raise

    def wait_for_address(self):
        """Raises database.Missing when the machine ends first or has none in time."""
        until = time.monotonic() + START
        while not ADDRESS.search(self.machine.console()):
            if self.machine.process.poll() == hv_run.IN_USE:
                raise InUse(hv_run.words_in(said_in(self.log.name)))
            why = FAILED.search(self.machine.console())
            if why or self.machine.process.poll() is not None:
                raise database.Missing('the machine ended: %s; its output is in %s' % (
                    why.group(1).strip() if why else 'it did not say why', self.log.name))
            if time.monotonic() > until:
                raise database.Missing('the machine has not said an address in %d s; its output is'
                                       ' in %s' % (START, self.log.name))
            time.sleep(0.1)

    def address(self, name):
        """HOST:PORT on Windows of what an option of NAMES opened."""
        return '%s:%d' % (self.machine.host(), self.machine.ports[NAMES.index(name)])

    def poll(self):
        """None while it runs."""
        return self.machine.process.poll()

    @staticmethod
    def strays():
        """Nobody can bind it, so nothing has left what it was given."""
        return 0

    def kill(self):
        """Tells the machine to end, if it can be told: without an address it ends by itself."""
        if self.poll() is not None:
            return
        if ADDRESS.search(self.machine.console()):
            self.told = True
            self.machine.end()
        else:
            self.machine.leave()

    def wait(self):
        """A machine that nobody told has its own minute without an address before it ends."""
        try:
            self.machine.process.wait(END if self.told else START + END)
        except subprocess.TimeoutExpired:
            print('suite: ' + self.machine.give_up(), file=sys.stderr)
