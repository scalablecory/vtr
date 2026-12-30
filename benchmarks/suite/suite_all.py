#!/usr/bin/env python3
"""The baseline in one command, from a fresh checkout to the page.

  suite_all.py FOLDER --division 1/2/4            # all steps, in this order
  suite_all.py FOLDER --without check             # but this one; several with commas between them
  suite_all.py FOLDER --only build,trial          # these alone, on a computer that is in use
  suite_all.py FOLDER --try                       # all steps with three rows and loads of a second,
                                                  # in half an hour: whether this command works

  build        what is not there or not of these sources: the load tool, and a program for each
               server's shop and for its TechEmpower tests. What cannot be built here is told with
               the way to get it, before anything is built.
  contract     suite_contract.py: does each server do what the contract says, by each version of
               HTTP that a curl here speaks? The measurement does not ask this again, but for a
               program whose settings the step `connections` has changed.
  trial        suite.py --try --rows all: the whole path for each row, with loads of a second
  check        suite_check.py: each row by each version of HTTP
  connections  connections.py: with which settings each server is fastest
  measure      suite.py with these settings: ten starts of each server, by all five ways. With
               --ways or --rows it has a folder of its own, FOLDER/measure-h2 for --ways h2, so
               that one way a night uses what the other steps found once

With --try the last two steps are also ended in the middle, as Ctrl+C does it, and go on by the same
command, and a measurement of one way alone, with six starts of each server, comes after them.

A step that fails ends it, says what to look at, and what follows is not begun: a number of a
suite that works in part is none. The same command goes on where it ended. A contract, a trial and a
check that passed are not made again, unless a program was built anew.

--servers, --division, --ways, --rows and --starts are those of suite.py, for the measurement; the
trial and the check take every row and way (with --try the --rows, or else
%s). Close other programs before the last two steps: they wait two minutes for a
quiet computer and no longer.

It ends with 0 when every step did, with 130 after Ctrl+C, with 2 when something has to be got or
mended first, else with 1.
"""
import argparse
import hashlib
import json
import os
import re
import signal
import subprocess
import sys
import time

import connections
import dotnet_sdk
import installed
import suite
import suite_page
import suite_rows

HERE = suite.HERE
ROOT = suite.ROOT
STEPS = {
    'build': 'Building what is not there',
    'contract': 'Does each server do what the contract says?',
    'trial': 'Does the whole path work, for each row?',
    'check': 'Does each row work by each version of HTTP?',
    'connections': 'With which settings is each server fastest?',
    'measure': 'The measurement',
}
TRIED = 'me,db,connections'  # a call of the shop, one of TechEmpower's tests, and many connections
INSTALLS = 'plan/briefs/linux-baseline.md, "What it needs"'
CONTRACT = [os.path.join(HERE, file) for file in ('conformance.py', 'techempower.py', 'trips.py',
                                                  'warmed.py')]
# What suite.py and connections.py leave when they made a start; what they leave last has no number.
A_START = re.compile(r'(-\d\d|, start 1)\.json$')
ASKED_FOR = {'connections.py': connections.asked_for, 'suite.py': suite.asked_for}
ENDS_IN = 120  # seconds that a program may take to end its servers and databases


def programs_for(servers):
    """Each server's program for its shop and the one for TechEmpower's tests."""
    return [(name, suite.program_of(name, scenario, False)) for name in servers
            for scenario in ('browse', 'json')]


def lacking(program, more):
    """The shared libraries that nobody has here, with `more` in the program's environment."""
    said = subprocess.run(['ldd', program], capture_output=True, text=True, check=False,
                          env={**os.environ, **more})
    return [line.split()[0] for line in said.stdout.splitlines() if 'not found' in line]


def missing(servers, todo):
    """What this command cannot make, each with the way to get it. `todo` is what is to be built."""
    here = installed.Installed(suite.database.folder())
    out = []

    def needs(what, name, path, how):
        if path is None:
            why = name + ' is not there'
        elif lacks := lacking(path, here.environment()):
            why = '%s needs %s, which is not there' % (path, ', '.join(lacks))
        else:
            return
        if here.is_own:
            how = 'nothing of the system is taken while %s/debs is there' % here.folder
        out.append('%s: %s: %s' % (what, why, how))
    needs('the databases', 'PostgreSQL %d or newer' % installed.POSTGRES, here.postgres,
          'sudo apt install postgresql-16')
    needs('the databases', 'memcached', here.memcached, 'sudo apt install memcached')
    names = {its.name for its, _ in todo}
    if any(name.startswith('tokio') for name in names):
        cargo, _ = here.cargo()
        needs("Tokio's server", 'Rust ' + installed.RUST, cargo[0] if cargo else None,
              'sudo apt install rustup && rustup toolchain install ' + installed.RUST)
    if 'aspnet' in servers:
        if any(name.startswith('aspnet') for name in names) and (why := dotnet_sdk.why_not()):
            out.append(why + ': sudo apt install dotnet-sdk-10.0')
        found = set()
        for _, its in programs_for(['aspnet']):
            built = its.name not in names
            # One that was built with the suite's folder has it beside itself.
            path = built and installed.there(
                os.path.join(ROOT, os.path.dirname(its.program), installed.QUIC))
            found.add(path or (None if built and here.is_own else here.quic()))
        for path in found:
            needs("ASP.NET Core's server by HTTP/3", 'MsQuic (%s)' % installed.QUIC, path,
                  "sudo apt install libmsquic, from Microsoft's own package source")
    return out


def to_build(servers):
    """[(program, why)], without the load tool."""
    return [(its, why) for name, its in programs_for(servers) if (why := suite.stale(name, its))]


def command_of(target):
    """A command as programs.py has it, for this Python."""
    program, *words = target.split()
    return [sys.executable, os.path.join(ROOT, program), *words]


class Stopped(Exception):
    """A step did not end well: its exit status, and a text for a person."""

    def __init__(self, status, text):
        super().__init__(text)
        self.status = status


class All:
    def __init__(self, said, steps, run=None):
        self.said, self.steps = said, steps
        self.folder = os.path.abspath(said.folder)
        self.run = run or run_it
        # What was tried is never beside what is measured in one folder.
        self.found, begin = ('try-connections', 'try-measure') if said.short else (
            'connections', 'measure')
        # One way a night, or other rows later, have what the first four steps found.
        part = [*(said.ways if set(said.ways) != set(suite_page.WAYS) else []),
                *(said.rows.split(',') if said.rows else [])]
        self.measured = '-'.join([begin, *part])
        self.rows = (said.rows or TRIED) if said.short else 'all'  # of the trial and the check

    def path(self, name):
        return os.path.join(self.folder, name)

    def key(self, *more):
        """Of what a contract, a trial and a check are about: another program has another one."""
        what = [suite.LOAD, *(its.program for _, its in programs_for(self.said.servers)), *more]
        about = [self.said.servers, self.said.division, self.rows,
                 [suite.digest(os.path.join(ROOT, each)) for each in what]]
        return hashlib.sha256(json.dumps(about).encode()).hexdigest()[:8]

    def go(self):
        asked = self.ask_folders()
        for step in self.steps:
            print('\n=== %s: %s' % (step, STEPS[step]), flush=True)
            getattr(self, step)()
            asked = asked or self.ask_folders()  # what the first step built is there now
        print('\nAll steps ended well: %s.' % ', '.join(self.steps))
        if 'measure' in self.steps:
            print('The page is %s.' % self.path(self.measured + '/page.txt'))

    def ask_folders(self):
        """Refuses a folder that the last two steps would refuse after an hour of others: one begun
        with other programs. False: a program is not built yet, so this cannot be known."""
        if suite.not_built(suite.LOAD) or to_build(self.said.servers):
            return False
        # What it will be measured with is known when somebody looked for the settings.
        runs = {'connections': self.connections_runs(), 'measure': self.measure_runs() if (
            'connections' not in self.steps
            or os.path.exists(self.path(self.found + '/settings.json'))) else []}
        for step in self.steps:
            for file, folder, _, options in runs.get(step, []):
                if not os.path.isdir(self.path(folder)):
                    continue
                try:
                    ASKED_FOR[file](self.words(file, folder, options)[3:]).check_folder()
                except suite.Cannot as why:
                    raise Stopped(2, '%s\nThe step %s would be refused, so no other is begun. Move '
                                  'that folder away, or give this command a new one.' % (
                                      why, step)) from None
        return True

    def words(self, file, folder, options):
        return [sys.executable, '-u', os.path.join(HERE, file), self.path(folder),
                '--servers', ','.join(self.said.servers), *options]

    def program(self, step, file, folder, *options):
        """Runs one of the suite's programs, with its page in FOLDER/`folder`."""
        if status := self.run(self.words(file, folder, options)):
            raise self.failed(step, status, folder)

    def failed(self, step, status, folder):
        return Stopped(status, '%s ended with %d. What it says is above, and its folder is %s. '
                       'Mend it, or leave the step out with --without %s; the same command goes '
                       'on.' % (step, status, self.path(folder), step))

    def in_two(self, step, file, folder, last, *options):
        """The same, ended as by Ctrl+C when it has made a start, and begun again. `last` is the
        file that it leaves when all is done."""
        def starts():
            return {os.path.join(where, name): os.stat(os.path.join(where, name)).st_mtime_ns
                    for where, _, names in os.walk(self.path(folder))
                    for name in names if A_START.search(name)}
        if os.path.exists(self.path(os.path.join(folder, last))):
            self.program(step, file, folder, *options)
            return
        before = starts()
        print('-- %s is ended in the middle, as by Ctrl+C, and goes on' % step, flush=True)
        status = self.run(self.words(file, folder, options), lambda: starts() != before)
        kept = starts()
        if status not in (0, 130) and kept == before:
            raise self.failed(step, status, folder)
        if status != 130 or kept == before:
            raise Stopped(status or 1, '%s was to end with 130 after Ctrl+C, when it had made a '
                          'start, and ended with %d. Its folder is %s.' % (
                              step, status, self.path(folder)))
        self.program(step, file, folder, *options)
        if again := [name for name, at in kept.items() if starts().get(name) != at]:
            raise Stopped(1, '%s went on after Ctrl+C and did not keep what it had: %s' % (
                step, ', '.join(again)))

    def once(self, step, file, *options, about=()):
        """A step that is over when it passed with these programs and the files `about`."""
        folder = '%s-%s' % (step, self.key(*about))
        note = self.path(folder + '.passed')
        if os.path.exists(note):
            print('It passed with these programs: %s' % self.path(folder + '/page.txt'))
            return
        self.program(step, file, folder, *options)
        with open(note, 'w', encoding='utf-8'):
            pass

    def divided(self):
        return ('--division', self.said.division) if self.said.division else ()

    # The steps.

    def build(self):
        todo = to_build(self.said.servers)
        if out := missing(self.said.servers, todo):
            raise Stopped(2, '\n  '.join(['this is missing:', *out, 'See ' + INSTALLS]))
        if 'h3' in self.said.ways and not suite.conformance.asking.can('h3'):
            print("The contract's cases by HTTP/3 are not run: no curl that speaks HTTP/3. The "
                  'load tool measures and checks it all the same.')
        load = suite.not_built(suite.LOAD)
        preset = suite.programs_of.SHIPPED
        commands = (['tools/check.py build -p %s load' % preset] if load else []) + [
            its.target for its, _ in todo]
        for target in commands:
            print('-- %s' % target, flush=True)
            if status := self.run(command_of(target)):
                raise Stopped(130 if status == 130 else 1, '%s ended with %d' % (target, status))
        if wrong := [why for why in [suite.not_built(suite.LOAD), *(
                why for _, why in to_build(self.said.servers))] if why]:
            raise Stopped(1, '\n  '.join(['it was built and is still not right:', *wrong]))
        print('All programs are there.' if commands else 'Nothing was to be built.')

    def contract(self):
        self.once('contract', 'suite_contract.py', *self.divided(), about=CONTRACT)

    def trial(self):
        self.once('trial', 'suite.py', '--try', '--rows', self.rows, *self.divided())

    def check(self):
        self.once('check', 'suite_check.py',
                  *(['--rows', self.rows] if self.rows != 'all' else []))

    def run_all(self, step, runs):
        for file, folder, last, options in runs:
            if last:
                self.in_two(step, file, folder, last, *options)
            else:
                self.program(step, file, folder, *options)

    def connections(self):
        self.run_all('connections', self.connections_runs())

    def measure(self):
        self.run_all('measure', self.measure_runs())

    # What these two run: [(program, folder, the last file of one that is ended in the middle or
    # None, options)].

    def connections_runs(self):
        return [('connections.py', self.found, 'settings.json' if self.said.short else None,
                 [*self.divided(), *(['--try'] if self.said.short else [])])]

    def measure_runs(self):
        found, asked = (self.path(name) for name in (
            self.found + '/settings.json', 'contract-' + self.key(*CONTRACT)))
        # The settings that a trial found mean nothing, so what the contract says of a shop with
        # them is asked in the short form alone.
        contract = ['--contract', asked] if os.path.isdir(asked) else []
        settings = ['--settings', found] if os.path.exists(found) else []
        whole = ('suite.py', self.measured, None, [
            *self.divided(), *(['--try'] if self.said.short else
                               ['--starts', str(self.said.starts), *contract]),
            '--ways', ','.join(self.said.ways),
            *(['--rows', self.said.rows] if self.said.rows else []), *settings])
        if not self.said.short:
            return [whole]
        # One way alone, with so many starts that the page has verdicts.
        row = suite_rows.ROWS[self.rows.split(',')[0] if self.rows != 'all' else 'me']
        ways = [way for way in self.said.ways if way in row.ways]
        way = 'h2' if 'h2' in ways else ways[0]
        name = next(name for name, its in suite_rows.ROWS.items() if its is row)
        return [whole, ('suite.py', '-'.join(['try-alone', way, name]), 'page.txt', [
            *self.divided(), '--try', '--starts', str(suite_page.ENOUGH), *contract,
            '--ways', way, '--rows', name, *settings])]


def run_it(words, seen=None):
    """Its exit status. Ctrl+C is for the program that runs: it ends its servers and databases, and
    needs a while for that. What ends this one is passed on to it. When `seen` says that it is time,
    it gets the signal of Ctrl+C from here."""
    with subprocess.Popen(words, cwd=ROOT,
                          preexec_fn=suite.database.ends_with_us(signal.SIGTERM)) as program:
        before = {
            signal.SIGINT: signal.signal(signal.SIGINT, lambda *_: None),
            signal.SIGTERM: signal.signal(signal.SIGTERM,
                                          lambda *_: program.send_signal(signal.SIGTERM))}
        try:
            while seen and program.poll() is None:
                if seen():
                    program.send_signal(signal.SIGINT)
                    try:
                        return program.wait(ENDS_IN)
                    except subprocess.TimeoutExpired:
                        program.kill()
                        raise Stopped(1, 'after Ctrl+C it did not end within %d s, and may have '
                                      'left servers and databases' % ENDS_IN) from None
                time.sleep(0.1)
            return program.wait()
        finally:
            for which, what in before.items():
                signal.signal(which, what)


def asked_for(words):
    parser = argparse.ArgumentParser(description=__doc__ % TRIED,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', metavar='FOLDER')
    parser.add_argument('--try', action='store_true', dest='short')
    which = parser.add_mutually_exclusive_group()
    which.add_argument('--without', metavar='STEP,..', help='of ' + ', '.join(STEPS))
    which.add_argument('--only', metavar='STEP,..')
    parser.add_argument('--servers', default=','.join(suite.SERVERS))
    parser.add_argument('--division', metavar='SERVER/TOOL/DATABASES')
    parser.add_argument('--ways', default=','.join(suite_page.WAYS))
    parser.add_argument('--rows', help='all, or some of these: ' + ', '.join(suite_rows.ROWS))
    parser.add_argument('--starts', type=int, default=10)
    said = parser.parse_args(words)
    said.servers = suite.names_of(said.servers, suite.SERVERS, 'servers')
    said.ways = suite.names_of(said.ways, suite_page.WAYS, 'ways')
    if said.rows and said.rows != 'all':
        suite.names_of(said.rows, suite_rows.ROWS, 'rows')
    if said.starts < 1:
        raise suite.Cannot('--starts takes 1 or more')
    # Now, not after an hour of trials.
    suite.Division(said.division, suite.one_of_each_core(os.sched_getaffinity(0)))
    asked = said.only or said.without
    named = suite.names_of(asked, STEPS, 'only' if said.only else 'without') if asked else []
    steps = [step for step in STEPS if (step in named) == bool(said.only)]
    return All(said, steps)


def main():
    try:
        its = asked_for(sys.argv[1:])
        os.makedirs(its.folder, exist_ok=True)
        its.go()
    except Stopped as why:
        if why.status == 130:
            print('\nsuite_all: ended by you. The same command goes on.', file=sys.stderr)
            return 130
        print('\nsuite_all: %s' % why, file=sys.stderr)
        return 2 if why.status == 2 else 1
    except (suite.Cannot, suite.database.Missing) as why:
        print('suite_all: %s' % why, file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print('\nsuite_all: ended by you. The same command goes on.', file=sys.stderr)
        return 130
    return 0


if __name__ == '__main__':
    sys.exit(main())
