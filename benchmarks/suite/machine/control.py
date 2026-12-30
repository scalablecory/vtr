"""The way into the databases' machine for the suite: ssh, by the key that was made with its disk.

What goes this way is control alone: starting the databases, looking at rows, logs and times. No
server and no load tool uses it; they call the machine's own address.

The machine says on its console who it is (machine.py). Its key is new at each start, and nobody
else is believed. When a connection breaks, the next call makes another one: the databases go on
meanwhile, and the machine ends only after ten minutes without any.
"""
import contextlib
import itertools
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

sys.path[:0] = [os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
import database  # noqa: E402

PATIENCE = 60  # seconds for a connection
SAID = re.compile(r'^databases: (key|address|kernel|ended:|no) ?(.*?)\r?\n', re.M)
FULL = re.compile(r'[^\r\n]*No space left on device|[Oo]ut of memory: Killed process \d+ \([^)]*\)')


class Lost(database.Missing):
    """The machine cannot be reached, or a command in it failed; the text is for a person."""


def told(console):
    """What the machine has said of itself, by the first word: `key` and `address` once it can be
    called, `ended:` when it turned itself off."""
    return dict(SAID.findall(console))


def full(text):
    """The first word in it of a disk or a memory that had no more room; empty: there is none."""
    found = FULL.search(text)
    return found[0].strip() if found else ''


class Control:
    """`way` are the words of ssh that lead there: a port of this computer, or a ProxyCommand.
    `why` gives what the machine did by its own words ("turned itself off: ..."), or nothing."""

    def __init__(self, key, host_key, way, why=lambda: ''):
        self.key, self.host_key, self.why = key, host_key, why
        self.folder = tempfile.mkdtemp(prefix='vtr-db-')  # short: a socket's name has 108 bytes
        self.forwards = []
        self.master = None  # the ssh that has the connection
        self.closed = self.told = False
        known = os.path.join(self.folder, 'known')
        with open(known, 'w', encoding='ascii') as f:
            f.write('databases %s\n' % host_key)
        self.words = ['ssh', '-F', '/dev/null', '-i', key, '-S', self.path('master'), '-T']
        for each in ('IdentitiesOnly=yes', 'BatchMode=yes', 'HostKeyAlias=databases',
                     'StrictHostKeyChecking=yes', 'UserKnownHostsFile=' + known,
                     'GlobalKnownHostsFile=/dev/null', 'UpdateHostKeys=no', 'LogLevel=ERROR',
                     'ConnectTimeout=%d' % PATIENCE,
                     # A computer with much to do is no reason to give up: ten minutes.
                     'ServerAliveInterval=30', 'ServerAliveCountMax=20',
                     'StreamLocalBindUnlink=yes', 'ExitOnForwardFailure=yes'):
            self.words += ['-o', each]
        self.way = list(way)

    def path(self, name):
        return os.path.join(self.folder, name)

    def ssh(self, *words, **options):
        return subprocess.run([*self.words, *words], capture_output=True, check=False, **options)

    def connect(self):
        """Once for all calls, and again when it broke."""
        if self.ssh('-O', 'check', 'databases').returncode == 0:
            return
        # The socket of an ssh that was killed: a new one would run without its own.
        with contextlib.suppress(FileNotFoundError):
            os.unlink(self.path('master'))
        self.end_master()
        # Into a file: the ProxyCommand lives as long as the connection and keeps what it was given
        # as its errors, so a pipe would never end.
        with tempfile.TemporaryFile() as said:
            # `cat` ends with its input, which this program alone holds: a suite that was killed
            # leaves no connection behind, which would keep the machine up for hours. Not with -f,
            # which lets go of us, and not by the end of a thread, as a parent's death signal does.
            # In a session of its own: after Ctrl-C the suite needs it to turn the machine off.
            self.master = subprocess.Popen(  # pylint: disable=consider-using-with
                [*self.words, '-M', *self.way, *itertools.chain(*self.forwards), 'root@databases',
                 'cat'], stdin=subprocess.PIPE, stdout=said, stderr=said, start_new_session=True)
            end = time.monotonic() + PATIENCE + 10
            while self.ssh('-O', 'check', 'databases').returncode != 0:
                if self.master.poll() is not None:
                    said.seek(0)
                    raise self.lost('lets nobody in: %s' %
                                    said.read().decode(errors='replace').strip())
                if time.monotonic() > end:
                    self.end_master()
                    raise self.lost('did not answer in %d s' % (PATIENCE + 10))
                time.sleep(0.05)

    def end_master(self):
        """The connection of before, if there was one, is over when this returns."""
        if self.master:
            self.master.stdin.close()
            try:
                self.master.wait(2)
            except subprocess.TimeoutExpired:
                self.master.kill()
                self.master.wait()
            self.master = None

    def lost(self, what):
        """One line, since the suite keeps the first one alone."""
        return Lost('the databases\' machine ' + (self.why() or ' '.join(what.split())))

    def run(self, *command, text='', user='root', check=True):
        """A command in the machine, to its end; what it printed."""
        self.connect()
        if user != 'root':
            command = 'runuser', '-u', user, '--', *command
        done = self.ssh('databases', shlex.join(command), input=text.encode())
        if done.returncode == 255 or (check and done.returncode != 0):
            raise Lost('%s: status %d: %s' % (command[0], done.returncode,
                                              done.stderr.decode(errors='replace').strip()[-2000:]))
        return done.stdout.decode()

    def send(self, folder, files):
        """Copies files, `bench`'s own there, into a folder that it makes."""
        packed = subprocess.run(
            ['tar', '-c', '--owner=bench:1000', '--group=bench:1000', '--transform=s,.*/,,',
             '--absolute-names', *files], stdout=subprocess.PIPE, check=True).stdout
        self.connect()
        done = self.ssh('databases', 'install -d -o bench -g bench %s && tar -x -C %s' % (
            (shlex.quote(folder),) * 2), input=packed)
        if done.returncode != 0:
            raise Lost('the files were not sent: ' + done.stderr.decode(errors='replace').strip())

    def forward(self, here, there):
        """Whoever connects to `here` reaches `there` in the machine. Each is a socket's file or
        ADDRESS:PORT."""
        words = ['-L', '%s:%s' % (here, there)]
        self.connect()
        done = self.ssh('-O', 'forward', *words, 'databases')
        if done.returncode != 0:
            raise Lost('no way to %s: %s' % (there, done.stderr.decode(errors='replace').strip()))
        self.forwards.append(words)

    def end_forward(self, here, there):
        words = ['-L', '%s:%s' % (here, there)]
        self.forwards.remove(words)
        self.ssh('-O', 'cancel', *words, 'databases')
        if here.startswith('/'):
            with contextlib.suppress(FileNotFoundError):
                os.unlink(here)

    def close(self, turn_off=False):
        """`turn_off` ends the machine too; returns whether it was told. A second call does
        nothing more."""
        if self.closed:
            return self.told
        self.closed = True
        if turn_off:
            with contextlib.suppress(Lost):  # it is off already, or ends by itself
                self.run('systemctl', '--no-block', 'poweroff', check=False)
                self.told = True
        self.ssh('-O', 'exit', 'databases')
        self.end_master()
        shutil.rmtree(self.folder, ignore_errors=True)
        return self.told


def wait_for(console, seconds, ended=lambda: False):
    """The machine's own words once it can be called. `console` returns all that it has said."""
    end = time.monotonic() + seconds
    while True:
        words = told(console())
        if 'address' in words:
            return words
        if 'no' in words:
            raise Lost('the databases\' machine has no ' + words['no'])
        if ended() or time.monotonic() > end:
            raise Lost('the databases\' machine did not say its address in %d s' % seconds)
        time.sleep(0.2)
