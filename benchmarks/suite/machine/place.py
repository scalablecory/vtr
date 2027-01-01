"""Where the databases of a run are: in WSL beside this program, or in a machine of their own.

A program of the suite that got --databases NAME calls take(), which starts the machine and has it
end with the program. What it starts in turn finds the machine by an entry of its environment, NOTE,
the name of a file with the machine's address and key. So here() gives the databases of the same
place to all of them, and of() says which it is.
"""
import atexit
import contextlib
import fcntl
import functools
import json
import os
import re
import shlex
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(SUITE))
sys.path[:0] = [HERE, SUITE]
import control  # noqa: E402
import database  # noqa: E402
import there  # noqa: E402
import wire  # noqa: E402

NOTE = database.NOTE
NAME = 'build/databases-machine'  # of a checkout: what make_disk.py was told
CORES = 2
# The longest run that each runner takes (tools/hyperv/runner.ps1), in seconds, and MB of memory.
# The first is there for as long as nobody has installed the second. It has no disk for the
# databases, so they are in its memory too: that is why it has more.
MACHINES = {'vtr-test': (3600, 4096), 'vtr-databases': (43200, 2048)}
QEMU = 'qemu'  # a trial without Windows, for servers in WSL
SYSTEM = re.compile(r'(\S+), (\d+) cores, (\d+) MiB, data on (.+)')  # as machine.py says it
SETS = 2  # of the databases at once, by the machine's memory; one where they are in it


class Place:
    """The machine that a note names. `at` is what a server is told, `address` the machine's own;
    `ports` are the pairs that this computer reaches where only some are passed on."""

    def __init__(self, note):
        self.note = note
        self.at, self.address = note['at'], note['address']
        self.is_trial = note['ports'] is not None  # QEMU passes connections on

    @functools.cached_property
    def way(self):
        """This program's own connection. It ends with the program."""
        its = control.Control(self.note['key'], self.note['host key'], self.note['way'],
                              self.why_it_ended)
        atexit.register(its.close)
        return its

    def why_it_ended(self):
        """What it did, by its own last words; empty: it said none."""
        try:
            with open(self.note['console'], encoding='utf-8', errors='replace') as f:
                said = f.read()
        except OSError:
            return ''
        if full := control.full(said):
            return 'had no more room: ' + full
        ended = control.told(said).get('ended:')
        return 'turned itself off: ' + ended if ended else ''

    def databases(self, more, cold):
        its = there.Databases(self.way, self.address, more, cold, at=self.at)
        if self.note['ports']:
            its.postgres, its.memcached = self.free_pair()
        return its

    def free_pair(self):
        """One that no other program has. It is this one's until its end: a part of a check starts
        its databases more than once."""
        if not hasattr(self, 'pair'):
            for i, pair in enumerate(self.note['ports']):
                lock = open('%s.%d' % (os.environ[NOTE], i), 'w', encoding='ascii')
                with contextlib.suppress(OSError):
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    self.pair, self.lock = pair, lock
                    break
            else:
                raise database.Missing('the databases\' machine has room for %d sets of them, and '
                                       'they are taken' % len(self.note['ports']))
        return self.pair

    def settings(self):
        """What belongs to the measure."""
        return {**{each: self.note[each] for each in ('title', 'cores', 'memory', 'kernel')},
                'files': self.files()}

    def files(self):
        return 'in its memory' if self.note['data'] == 'memory' else 'on a disk'

    def text(self):
        return ('The databases ran in a virtual machine of their own, %s, with %d processors, %d MB'
                ' of memory and Linux %s. Their files were %s. Each server called them there '
                'itself.' % (*(self.note[each] for each in ('title', 'cores', 'memory', 'kernel')),
                             self.files()))

    def refuse_faults(self):
        """Raises database.Missing when what conformance.py does to the machine's network is still
        there: it would be in every number."""
        if wrong := wire.what_is_set(self.way):
            raise database.Missing('the databases\' machine is not to be measured: ' + wrong)


def of(elsewhere=False):
    """The Place, or None: the databases run in WSL. Raises database.Missing instead of None for
    servers `elsewhere`, on Windows or on Hyper-V, which do not reach them there."""
    name = os.environ.get(NOTE)
    if elsewhere and not name:
        raise database.Missing('servers on Windows and on Hyper-V do not reach databases in WSL: '
                               '--databases %s starts a machine for them' % ' or '.join(MACHINES))
    return place_in(name) if name else None


@functools.lru_cache(maxsize=1)
def place_in(name):
    try:
        with open(name, encoding='utf-8') as f:
            return Place(json.load(f))
    except OSError as why:
        raise database.Missing('the databases\' machine is gone with the program that started it:'
                               ' %s' % why) from why


def here(more=None, cold=database.COLD):
    """The databases, not started yet, where this run has them."""
    its = of()
    return its.databases(more, cold) if its else database.Databases(more, cold)


def machine_of(name, folder):
    """Starts it. What only one kind needs is imported there."""
    if name == QEMU:
        import in_qemu  # noqa: PLC0415
        pairs = [[database.free_port(), database.free_port()] for _ in range(SETS)]
        return in_qemu.Machine(folder, [port for pair in pairs for port in pair], CORES,
                               same=True), pairs
    import in_hyperv  # noqa: PLC0415
    seconds, memory = MACHINES[name]
    return in_hyperv.Machine(folder, CORES, memory, seconds, name), None


def folders(root=ROOT):
    """Where this checkout looks for the disk: in its own folder, then in that of the main checkout,
    when it is a worktree of one."""
    own = os.path.join(root, NAME)
    try:
        git = subprocess.run(
            ['git', '-C', root, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
            check=True, capture_output=True, text=True).stdout.rstrip('\n')
    except (OSError, subprocess.CalledProcessError):
        return [own]  # a copy without its history
    main = os.path.join(os.path.dirname(git), NAME)
    if os.path.basename(git) != '.git' or os.path.realpath(main) == os.path.realpath(own):
        return [own]
    return [own, main]


def with_disk(places):
    """The first of these folders that has the disk. Raises database.Missing."""
    for each in places:
        if os.path.exists(os.path.join(each, 'databases.vhdx')):
            return each
    raise database.Missing(
        'the databases\' machine has no disk yet, %s: benchmarks/suite/machine/make_disk.py '
        '--folder %s makes it%s' % (
            ' and '.join('not in ' + each for each in places), shlex.quote(places[-1]),
            ', for all worktrees' if len(places) > 1 else ''))


def take(name, windows, folder=None):
    """From here on the databases of this program, and of those that it starts, are in the machine
    NAME; None leaves them where they are. `windows` says where the servers run, `folder` where the
    disk is, if not in one of folders(). Raises database.Missing."""
    if not name:
        of(windows)
        return
    if name not in (*MACHINES, QEMU):
        raise database.Missing('--databases takes one of %s, not "%s"' % (
            ', '.join((*MACHINES, QEMU)), name))
    if (name == QEMU) == windows:
        raise database.Missing(
            'servers on Windows do not reach a machine in QEMU: --databases takes %s for them' %
            ' or '.join(MACHINES) if windows else
            'servers in WSL do not reach a machine on Hyper-V: they have the databases in WSL')
    folder = with_disk([folder] if folder else folders())
    print('starting the databases\' machine (%s)' % name, file=sys.stderr, flush=True)
    its, pairs = machine_of(name, folder)
    its.__enter__()
    atexit.register(its.__exit__, None, None, None)
    way = its.control()
    said = control.told(its.console())
    address = said['address']
    kernel, cores, memory, data = SYSTEM.fullmatch(said['kernel']).groups()
    note = {'title': 'in QEMU' if name == QEMU else name + ' on Hyper-V', 'cores': int(cores),
            # Linux says what it has left beside itself: 3909 of 4096, a little else each time.
            'memory': -(-int(memory) // 256) * 256, 'kernel': kernel, 'address': address,
            'data': data, 'sets': 1 if data == 'memory' else SETS,
            'at': database.LOCAL if name == QEMU else address, 'ports': pairs,
            'key': way.key, 'host key': way.host_key, 'way': way.way, 'console': its.console_file()}
    path = way.path('place.json')  # its folder is this user's alone, and goes with the machine
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(note, f)
    os.environ[NOTE] = path


def add_option(parser):
    """--databases, for a program that uses argparse."""
    parser.add_argument('--databases', choices=(*MACHINES, QEMU), metavar='MACHINE',
                        help='PostgreSQL and memcached in a virtual machine of their own, which '
                             'this starts and ends: %s on Hyper-V, or %s for a trial with servers '
                             'in WSL' % (' or '.join(MACHINES), QEMU))
