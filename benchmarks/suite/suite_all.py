#!/usr/bin/env python3
"""The baseline in one command, from a fresh checkout to the page.

  suite_all.py FOLDER --division 1/2/4            # all steps, in this order
  suite_all.py FOLDER --without check             # but this one; several with commas between them
  suite_all.py FOLDER --only build,trial          # these alone, on a computer that is in use
  suite_all.py FOLDER --try                       # all steps with three rows and loads of a second,
                                                  # in 12 minutes: whether this command works here

  build        what is not there or not of these sources: the load tool, and a program for each
               server's shop and for its TechEmpower tests. What cannot be built here is told with
               the way to get it, before anything is built.
  trial        suite.py --try --rows all: the whole path for each row, with loads of a second
  check        suite_check.py: each row by each version of HTTP
  connections  connections.py: with which settings each server is fastest
  measure      suite.py with these settings: ten starts of each server, by all five ways. With
               --ways or --rows it has a folder of its own, FOLDER/measure-h2 for --ways h2, so
               that one way a night uses what the other steps found once

A step that fails ends it, says what to look at, and what follows is not begun: a number of a
suite that works in part is none. The same command goes on where it ended. A trial and a check that
passed are not made again, unless a program was built anew.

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
import signal
import subprocess
import sys

import dotnet_sdk
import suite
import suite_page
import suite_rows

HERE = suite.HERE
ROOT = suite.ROOT
STEPS = {
    'build': 'Building what is not there',
    'trial': 'Does the whole path work, for each row?',
    'check': 'Does each row work by each version of HTTP?',
    'connections': 'With which settings is each server fastest?',
    'measure': 'The measurement',
}
TRIED = 'me,db,connections'  # a call of the shop, one of TechEmpower's tests, and many connections
LIBRARIES = 'debs/usr/lib/x86_64-linux-gnu'
INSTALLS = 'plan/briefs/linux-baseline.md, "What it needs"'
# What a computer without a .NET SDK that builds them does for the shops on .NET.
COPY = '''install a newer SDK, or copy both shops from the PC, where the same commit is checked
      out and benchmarks/suite/servers/build.py aspnet and aspnet-techempower have built them:
        there: tar -C build/suite -czf dotnet-shops.tar.gz %s
        here:  mkdir -p build/suite && tar -C build/suite -xzf dotnet-shops.tar.gz
      or leave the server out with --servers vtr,tokio'''


def programs_for(servers):
    """Each server's program for its shop and the one for TechEmpower's tests."""
    return [(name, suite.program_of(name, scenario, False)) for name in servers
            for scenario in ('browse', 'json')]


def lacking(program, libraries):
    """The shared libraries that nobody has here."""
    said = subprocess.run(['ldd', program], capture_output=True, text=True, check=False,
                          env={**os.environ, 'LD_LIBRARY_PATH': libraries})
    return [line.split()[0] for line in said.stdout.splitlines() if 'not found' in line]


def how_to_copy():
    folders = [os.path.dirname(its.program).removeprefix('build/suite/')
               for _, its in programs_for(['aspnet'])]
    return COPY % ' '.join(folders)


def missing(servers, ways, todo):
    """What this command cannot make, each with the way to get it. `todo` is what is to be built."""
    bench = suite.database.folder()
    libraries = os.path.join(bench, LIBRARIES)
    out = []

    def needs(what, *paths):
        for path in paths:
            if not os.path.exists(path):
                out.append('%s: %s is not there: %s' % (what, path, INSTALLS))
            elif lacks := lacking(path, libraries):
                out.append('%s: %s needs %s, which is not there: %s' % (
                    what, path, ', '.join(lacks), INSTALLS))
    needs('the databases', os.path.join(bench, 'debs/usr/lib/postgresql/16/bin/postgres'),
          os.path.join(bench, 'debs/usr/bin/memcached'))
    if 'h3' in ways and not suite.conformance.asking.can('h3'):
        out.append('the check of HTTP/3: a curl that speaks it is not there: ' + INSTALLS)
    names = {its.name for its, _ in todo}
    if any(name.startswith('tokio') for name in names):
        needs("Tokio's server", os.path.join(bench, 'cargo/bin/cargo'))
    if any(name.startswith('aspnet') for name in names):
        if why := dotnet_sdk.why_not():
            out.append('%s: %s' % (why, how_to_copy()))
        else:  # which build.py puts beside the program
            needs("ASP.NET Core's server by HTTP/3", os.path.join(libraries, 'libmsquic.so.2'))
    elif 'aspnet' in servers and not names & {'aspnet', 'aspnet-techempower'}:
        for _, its in programs_for(['aspnet']):
            quic = os.path.join(ROOT, os.path.dirname(its.program), 'libmsquic.so.2')
            needs("ASP.NET Core's server by HTTP/3", quic)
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

    def key(self):
        """Of what a trial and a check are about: another program has another one."""
        what = [suite.LOAD, *(its.program for _, its in programs_for(self.said.servers))]
        about = [self.said.servers, self.said.division, self.rows,
                 [suite.digest(os.path.join(ROOT, each)) for each in what]]
        return hashlib.sha256(json.dumps(about).encode()).hexdigest()[:8]

    def go(self):
        for step in self.steps:
            print('\n=== %s: %s' % (step, STEPS[step]), flush=True)
            getattr(self, step)()
        print('\nAll steps ended well: %s.' % ', '.join(self.steps))
        if 'measure' in self.steps:
            print('The page is %s.' % self.path(self.measured + '/page.txt'))

    def program(self, step, file, folder, *options):
        """Runs one of the suite's programs, with its page in FOLDER/`folder`."""
        words = [sys.executable, '-u', os.path.join(HERE, file), self.path(folder),
                 '--servers', ','.join(self.said.servers), *options]
        if status := self.run(words):
            raise Stopped(status, '%s ended with %d. What it says is above, and its folder is %s. '
                          'Mend it, or leave the step out with --without %s; the same command goes '
                          'on.' % (step, status, self.path(folder), step))

    def once(self, step, file, *options):
        """A step that is over when it passed with these programs."""
        folder = '%s-%s' % (step, self.key())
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
        if out := missing(self.said.servers, self.said.ways, todo):
            raise Stopped(2, '\n  '.join(['this is missing:', *out]))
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

    def trial(self):
        self.once('trial', 'suite.py', '--try', '--rows', self.rows, *self.divided())

    def check(self):
        self.once('check', 'suite_check.py',
                  *(['--rows', self.rows] if self.rows != 'all' else []))

    def connections(self):
        self.program('connections', 'connections.py', self.found, *self.divided(), *self.short())

    def short(self):
        return ('--try',) if self.said.short else ()

    def measure(self):
        found = self.path(self.found + '/settings.json')
        self.program('measure', 'suite.py', self.measured, *self.divided(), *self.short(),
                     '--ways', ','.join(self.said.ways), '--starts', str(self.said.starts),
                     *(['--rows', self.said.rows] if self.said.rows else []),
                     *(['--settings', found] if os.path.exists(found) else []))


def run_it(words):
    """Its exit status. Ctrl+C is for the program that runs: it ends its servers and databases, and
    needs a while for that. What ends this one is passed on to it."""
    with subprocess.Popen(words, cwd=ROOT) as program:
        before = {
            signal.SIGINT: signal.signal(signal.SIGINT, lambda *_: None),
            signal.SIGTERM: signal.signal(signal.SIGTERM,
                                          lambda *_: program.send_signal(signal.SIGTERM))}
        try:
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
