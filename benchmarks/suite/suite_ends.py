#!/usr/bin/env python3
"""Ends a run of the suite in every way that there is, and says what of it is still there: nothing
may be, in WSL or on Windows. It also looks where all of it ran.

  suite_ends.py                      # vtr's server, each cell half a minute, on a busy computer too
  suite_ends.py --windows --databases vtr-databases
                                     # server and load tool as programs of Windows; the databases
                                     # have one machine for all cells, which nobody looks at here
  suite_ends.py --cells load:kill,contract:kill
                                     # some of them; --help has all
  suite_ends.py --program vtr=/a/folder/shop

A cell is what the run does at that moment and how it ends then. It does `load`, a load on the
server, or `contract`, the look whether the server does what contract.md says. The ends:

  ctrl-c, close      in its terminal, or with it
  term, kill         signals to the suite; no program can prepare for the second one
  kill-load, kill-server, kill-beside
                     the program is ended by force, and the suite has to notice
  kill-carrier       what carries the input and output of Windows' programs ends, and the suite
  end                nobody ends it

Each run is on a terminal of its own, in a shell that outlives it, as somebody has it who types the
command. That shell is bound to half of the processors that this program has, 4 at least.
`wsl --shutdown` is not among them: it would end this program too.

It ends with 0 when nothing was left in any cell and all ran where it should, with 1 when not, and
with 2 at the first run that did not get so far.
"""
import argparse
import contextlib
import fcntl
import glob
import os
import pty
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import termios
import time

HERE = os.path.dirname(os.path.abspath(__file__))
STAGES = 'load', 'contract'
ENDS = 'ctrl-c', 'close', 'term', 'kill', 'kill-load', 'kill-server', 'end'
ON_WINDOWS = 'kill-beside', 'kill-carrier'
DATABASES = 'postgres', 'memcached'
NOTE = 'VTR_DATABASES'  # database.NOTE: they are in a machine of their own
MARK = 'VTR_SUITE_ENDS'  # in the environment of all that a run starts
PATIENCE = 10  # seconds after its end until nothing may be there
START = 120
SYSTEM = '/mnt/c/Windows/System32/'
ASK_WINDOWS = ('Get-Process | Where-Object { $_.Path } | ForEach-Object '
               '{ "$($_.Id) $([long]$_.ProcessorAffinity) $($_.Path)" }')


def processes():
    """{number: (parent, when it started, its words, whether it has our mark)} of this system."""
    mark, found = ('%s=%d' % (MARK, os.getpid())).encode(), {}
    for each in glob.glob('/proc/[0-9]*'):
        with contextlib.suppress(OSError):  # it has ended, or is another user's
            with open(each + '/stat', encoding='utf-8', errors='replace') as f:
                fields = f.read().rsplit(')', 1)[1].split()
            with open(each + '/cmdline', 'rb') as f:
                words = f.read().replace(b'\0', b' ').decode(errors='replace')
            if fields[0] == 'Z':
                continue
            with open(each + '/environ', 'rb') as f:
                marked = mark in f.read().split(b'\0')
            found[int(each[6:])] = int(fields[1]), fields[19], words, marked
    return found


def on_windows():
    """{number: (its processors as a mask, its path)}."""
    said = subprocess.run([SYSTEM + 'WindowsPowerShell/v1.0/powershell.exe', '-NoProfile',
                           '-Command', ASK_WINDOWS], stdin=subprocess.DEVNULL, text=True,
                          capture_output=True, check=True, cwd='/mnt/c', errors='replace').stdout
    return those_that_run(said)


def those_that_run(said):
    """One that ends while it is asked has a line without its processors or its path."""
    lines = [re.fullmatch(r'(\d+) (\d+) (\S.*)', line.strip()) for line in said.splitlines()]
    return {int(its[1]): (int(its[2]), its[3]) for its in lines if its}


def outside(threads, given):
    """Of {name: processors that a thread may use}, those that may use others than the given."""
    return sorted(name for name, its in threads.items() if not its <= given)


def not_apart(places):
    """Which of {'server': processors, ..} share one, as a sentence; empty: none does."""
    names = sorted(places)
    return '; '.join('%s and %s share processors' % (one, other) for i, one in enumerate(names)
                     for other in names[i + 1:] if places[one] & places[other])


def runs(words, program):
    """Whether they are of the program, and not of a suite that is told `--program tokio=` it."""
    return program in words and '=' + program not in words


def is_database(words):
    """Whether they are of a database, and not of who asks one or is told where it is."""
    return words.startswith('postgres: ') or any(
        os.path.basename(word) in DATABASES for word in words.split()[:2])


class Run:
    """One run of the command `words`, bound to `given`. `programs` are what its load tool and its
    server are called by, {'load': path, 'server': path}; there on Windows when `theirs` has the
    paths of its programs, with 'beside' among them."""

    def __init__(self, words, given, programs, theirs=None):
        self.programs, self.theirs, self.known, self.said = programs, theirs or {}, {}, b''
        self.given, self.suite = given, None
        self.stores = () if os.environ.get(NOTE) else DATABASES  # those that run here
        self.before = set(self.windows())  # of another run, which are not ours to end
        self.terminal, inner = pty.openpty()

        def bind():
            os.sched_setaffinity(0, given)
            os.setsid()
            fcntl.ioctl(inner, termios.TIOCSCTTY, 0)
        # A shell that ends with the suite would take all of the terminal with it.
        self.shell = subprocess.Popen(
            ['sh', '-c', '"$@"; exec env -u %s sleep 600' % MARK, 'sh', *words], stdin=inner,
            stdout=inner, stderr=inner, preexec_fn=bind,
            env={**os.environ, MARK: str(os.getpid())})
        os.close(inner)
        os.set_blocking(self.terminal, False)
        self.suite = self.wait_for(lambda: [
            number for number, (parent, *_) in processes().items() if parent == self.shell.pid],
                                   'the suite')[0]

    def screen(self):
        """All that the run has printed so far."""
        with contextlib.suppress(OSError):  # nothing new, or no terminal any more
            while piece := os.read(self.terminal, 65536):
                self.said += piece
        return self.said.decode(errors='replace')

    def there(self):
        """{number: words} of what the run started and still runs here, but for the shell."""
        now = processes()
        ours = {number for number, its in now.items()
                if its[3] or self.known.get(number) == its[1]} - {self.shell.pid}
        while more := {number for number, its in now.items() if its[0] in ours} - ours:
            ours |= more  # PostgreSQL's children have written over their environment
        self.known.update((number, now[number][1]) for number in ours)
        return {number: now[number][2] for number in ours}

    def windows(self):
        """{number: (mask, name)} of its programs there."""
        paths = {path.lower(): name for name, path in self.theirs.items()}
        return {number: (given, paths[path.lower()]) for number, (given, path)
                in (on_windows() if self.theirs else {}).items() if path.lower() in paths}

    def ours_there(self):
        return {number: its for number, its in self.windows().items() if number not in self.before}

    def called(self, program):
        """The numbers of those here that have this among their words."""
        return [number for number, words in self.there().items() if runs(words, program)]

    def wait_for(self, ready, what):
        until = time.monotonic() + START
        while not (found := ready()):
            ended = self.suite and self.suite not in processes()
            if time.monotonic() > until or ended:
                raise RuntimeError('%s was not there %s: %s' % (
                    what, 'when the suite ended' if ended else 'in %d s' % START,
                    self.screen()[-1000:]))
            time.sleep(0.05)
        return found

    def reach(self, stage):
        """Waits until the run does this, with its databases and its server."""
        for program in ([self.programs['load']] if stage == 'load' else ['conformance.py']):
            self.wait_for(lambda name=program: self.called(name), program)
        for program in (*self.stores, self.programs['server']):
            self.wait_for(lambda name=program: self.called(name), program)

    def misplaced(self):
        """What runs where it should not, during a load."""
        threads, places = {}, {}
        for number, words in self.there().items():
            role = 'databases' if is_database(words) else next(
                (role for role, program in self.programs.items() if runs(words, program)), None)
            with contextlib.suppress(OSError):  # it has ended meanwhile
                for thread in os.listdir('/proc/%d/task' % number):
                    its = os.sched_getaffinity(int(thread))
                    threads['%s (%s)' % (words[:60], thread)] = its
                    if role:
                        places.setdefault(role, set()).update(its)
        for number, (mask, name) in self.ours_there().items():
            if name in self.programs:
                places[name] = {i for i in range(mask.bit_length()) if mask >> i & 1}
            elif mask.bit_count() > len(self.given):
                threads['%s (%d) on Windows' % (name, number)] = {-1}
        return self.wrong_with(threads, places)

    def wrong_with(self, threads, places):
        """`threads` are {name: processors that it may use}, `places` {'server': its, ..}."""
        roles = ['server', 'load', *(['databases'] if self.stores else [])]
        if missing := set(roles) - set(places):
            return 'not found: ' + ', '.join(sorted(missing))
        strayed = outside(threads, self.given)
        its = r'(\d+(?:,\d+)*)'
        said = re.search('the server on %s, the load tool on %s(?:, the databases on %s)?' % (
            its, its, its), self.screen())
        told = said and [{int(each) for each in part.split(',')} for part in said.groups() if part]
        return '; '.join(filter(None, (
            'outside of the shell\'s processors: ' + ', '.join(strayed) if strayed else '',
            not_apart(places),
            '' if told == [places[role] for role in roles] else
            'it printed %s first and has %s' % (told, places))))

    def end(self, how):
        if how == 'ctrl-c':
            os.write(self.terminal, b'\3')
        elif how == 'close':
            self.screen()
            os.close(self.terminal)
        elif how in ('term', 'kill'):
            os.kill(self.suite, signal.SIGTERM if how == 'term' else signal.SIGKILL)
        elif how == 'kill-carrier':
            for number in [number for number, words in self.there().items()
                           if words.startswith('/init ')] + [self.suite]:
                with contextlib.suppress(ProcessLookupError):  # it was the parent of another
                    os.kill(number, signal.SIGKILL)
        elif how != 'end':
            name = how.removeprefix('kill-')
            if self.theirs:
                self.end_there(number for number, its in self.ours_there().items()
                               if its[1] == name)
            else:
                for number in self.called(self.programs[name]):
                    os.kill(number, signal.SIGKILL)

    @staticmethod
    def end_there(numbers):
        for number in numbers:
            subprocess.run([SYSTEM + 'taskkill.exe', '/F', '/PID', str(number)], cwd='/mnt/c',
                           stdin=subprocess.DEVNULL, capture_output=True, check=False)

    def left(self, patience):
        """The names of what is still there after so many seconds, and when nothing was."""
        began = time.monotonic()
        while True:
            self.screen()
            names = [words[:100] for words in self.there().values()]
            names += [name + ' on Windows' for _, name in
                      (() if names else self.ours_there().values())]
            took = time.monotonic() - began
            if not names or took > patience:
                return sorted(names), took
            time.sleep(0.05)

    def close(self):
        """Ends by force what is left, and tells nobody."""
        for number in self.there():
            with contextlib.suppress(ProcessLookupError):
                os.kill(number, signal.SIGKILL)
        self.end_there(self.ours_there())
        self.shell.kill()
        self.shell.wait()
        with contextlib.suppress(OSError):
            os.close(self.terminal)


def try_cell(stage, how, patience=PATIENCE, **run):
    """What was wrong, empty when nothing was, and the seconds until all had ended."""
    its = Run(**run)
    try:
        its.reach(stage)
        wrong = its.misplaced() if stage == 'load' else ''
        its.end(how)
        names, took = its.left(patience if how != 'end' else START)
        if names:
            wrong = '; '.join(filter(None, (wrong, 'still there after %.0f s: %s' % (
                took, ', '.join(names)))))
        return wrong, took
    finally:
        its.close()


def as_suite(stage, words):
    """This program as the suite: a trial of it whose loads are long enough to be ended in."""
    import suite  # noqa: PLC0415 - for this alone
    suite.Trial.seconds_of = lambda *_: 1 if stage == 'end' else START
    suite.Trial.sessions_for = lambda *_: suite.database.COLD
    if stage == 'contract':
        suite.Trial.conforms = suite.Suite.conforms
    sys.argv[1:] = words
    return suite.main()


def cells(windows):
    ends = (*ENDS, *(ON_WINDOWS if windows else ()))
    return ['load:' + how for how in ends] + ['contract:' + how for how in ends[:4]]


def main():
    if sys.argv[1:2] == ['--as-suite']:
        return as_suite(sys.argv[2], sys.argv[3:])
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--windows', action='store_true')
    parser.add_argument('--cells', help=','.join(cells(True)))
    parser.add_argument('--program', metavar='SERVER=FILE',
                        help='as suite.py has it; the others are started as they are built')
    given = sorted(os.sched_getaffinity(0))
    import beside  # noqa: PLC0415 - not for as_suite()
    import suite  # noqa: PLC0415
    suite.place.add_option(parser)
    asked = parser.parse_args()
    its_cells = asked.cells.split(',') if asked.cells else cells(asked.windows)
    if unknown := set(its_cells) - set(cells(asked.windows)):
        parser.error('no such cells: ' + ', '.join(sorted(unknown)))
    if asked.windows:
        suite.take_windows()
    given = suite.one_of_each_core(given)
    if len(given) < 4:
        parser.error('this shell may use %d cores, and it takes 4' % len(given))
    server, _, path = (asked.program or 'vtr=').partition('=')
    path = path or os.path.join(suite.ROOT,
                                suite.program_of(server, 'browse', asked.windows).program)
    programs = {'load': os.path.join(suite.ROOT, suite.LOAD), 'server': os.path.abspath(path)}
    theirs = {}
    if asked.windows:
        theirs = {name: beside.path(file) for name, file in
                  (*programs.items(), ('beside', beside.of_ours()))}
        programs = {name: theirs[name] for name in programs}
    try:
        suite.place.take(asked.databases, asked.windows)
    except suite.database.Missing as why:
        print('suite_ends: %s' % why, file=sys.stderr)
        return 2
    bad = 0
    for cell in its_cells:
        stage, how = cell.split(':')
        folder = tempfile.mkdtemp(prefix='suite-ends-')
        words = [sys.executable, os.path.abspath(__file__), '--as-suite',
                 'end' if how == 'end' else stage, folder + '/out', '--try', '--servers', server,
                 '--ways', 'http1', *(['--windows'] if asked.windows else []),
                 *(['--program', asked.program] if asked.program else [])]
        try:
            wrong, took = try_cell(stage, how, words=words, programs=programs, theirs=theirs,
                                   given=set(given[:max(4, len(given) // 2)]))
        except RuntimeError as why:  # the next ones would come no further
            print('suite_ends: %s: %s' % (cell, why), file=sys.stderr)
            return 2
        finally:
            shutil.rmtree(folder, ignore_errors=True)
        bad += bool(wrong)
        print('%-20s %s' % (cell, 'WRONG: ' + wrong if wrong else
                            'nothing left, %.1f s after' % took if how != 'end' else
                            'nothing left'), flush=True)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
