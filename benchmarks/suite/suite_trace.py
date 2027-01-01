#!/usr/bin/env python3
"""Shows in which functions a server spends its time under load, by one command.

  suite_trace.py vtr --windows --databases vtr-databases
                                                  # uProf, at half of the server's processors
  suite_trace.py vtr --windows --databases vtr-databases --counters core
                                                  # and its instructions, cycles and branches
  suite_trace.py vtr                              # VTune where it is, or else the kernel's samples
  suite_trace.py tokio --rate 20000 --scenario db --way h2

It starts fresh databases and the server, warms it up, finds the rate, and asks for that many
requests a second while ten seconds are collected. The folder then has:

  page.txt         the functions, the longest first, what the kernel did for a request, and below
                   them what the load tool measured
  functions.csv    all functions, with their seconds of processor time
  load.json, .txt  the load during which they were collected; counters-SET has one of its own, and
                   so have the system calls (calls.json)
  trace.json       the program, the commit, the rate, the processors and how busy the computer was
  profile/         what uProf or VTune itself wrote

It may run on a busy computer. Then it still says where the time goes, but its times say nothing of
how fast the server is.

--with takes `uprof` (Windows), `vtune` or `samples` (Linux). `samples` needs nothing installed and
no rights: the kernel notes once for each millisecond of a thread where it is. What the kernel does
for the server is one line with it, and with uProf. Below the functions stands what the system
counts of that part, for a request. On Linux it's then divided by system call too, in a minute
more, where the kernel gives the numbers of its events (tools/perf/calls.py says how).

--count-operations, for vtr on Linux, takes the same shop built to count (`shop_counted`): what it
asked io_uring for and why it entered the kernel, for a request (tools/perf/ring_counts.py).
"""
import argparse
import concurrent.futures
import contextlib
import csv
import dataclasses
import functools
import hashlib
import json
import math
import os
import re
import shlex
import signal
import subprocess
import sys
import time

import conformance
import database
import on_windows
import programs
import readable
import suite
import suite_page
import suite_rows

sys.path.insert(0, os.path.join(suite.ROOT, 'tools/perf'))
import calls  # noqa: E402
import kernel_side  # noqa: E402
import lock  # noqa: E402
import ring_counts  # noqa: E402
import sampling  # noqa: E402
import uprof  # noqa: E402
import vtune  # noqa: E402
import win_counters  # noqa: E402

LEAD = 3  # seconds of load before anything is collected
SLACK = 15  # seconds of load for a profiler's start and end
SEARCH = 3  # seconds at each rate that is tried
TOP = 30  # functions on the page
WIDE = 130  # letters of a function's name there
COLD = 0.05  # of the shop's requests take a session that no cache has
TOOLS = {'uprof': 'uProf', 'vtune': 'VTune', 'samples': "the kernel's samples"}


def rate_of(text):
    """('share', 50), ('rate', 20000) or ('full', None)."""
    if text == 'full':
        return 'full', None
    kind, digits = ('share', text[:-1]) if text.endswith('%') else ('rate', text)
    if not digits.isdecimal() or not 1 <= int(digits) <= (95 if kind == 'share' else 10**8):
        raise argparse.ArgumentTypeError(
            'takes a share of the server\'s processors up to 95%, as 50%, a number of requests a '
            'second, or `full`')
    return kind, int(digits)


def seconds_of(text):
    if not text.isdecimal() or not 1 <= int(text) <= 300:
        raise argparse.ArgumentTypeError('takes 1 to 300 seconds')
    return int(text)


def asked_for(words):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('server', choices=list(suite.SERVERS))
    parser.add_argument('--rate', type=rate_of, default=('share', 50), metavar='50%|N|full',
                        help="a share of the server's processors, or requests a second")
    parser.add_argument('--scenario', default='browse',
                        help='what is asked, as the load tool names it (default: browse)')
    parser.add_argument('--way', choices=list(suite_page.WAYS), default='http1')
    parser.add_argument('--windows', action='store_true',
                        help='the server and the load tool are programs of Windows')
    suite.place.add_option(parser)
    parser.add_argument('--with', dest='by', choices=list(TOOLS), help='the profiler')
    parser.add_argument('--counters', action='append', default=[], metavar='SET',
                        choices=list(win_counters.SETS),
                        help='Windows: count these too, under a load of their own: ' +
                             ', '.join(win_counters.SETS))
    parser.add_argument('--count-operations', action='store_true',
                        help='vtr on Linux: what its rings are asked for, and why it enters the '
                             'kernel, by a program that is built to count that')
    parser.add_argument('--seconds', type=seconds_of, default=10, help='to collect (default: 10)')
    parser.add_argument('--warm-up', type=seconds_of,
                        help='seconds of full load before (default: 10, and 120 for aspnet, which '
                             'compiles its code meanwhile)')
    parser.add_argument('--connections', type=int, default=suite.CONNECTIONS)
    parser.add_argument('--at-once', type=int, default=1, help='requests on each connection')
    parser.add_argument('--division', metavar='SERVER/TOOL/DATABASES')
    parser.add_argument('--folder', help='a new one (default: below build/suite-traces)')
    said = parser.parse_args(words)
    said.warm_up = said.warm_up or (120 if said.server == 'aspnet' else 10)
    return said


def stale(row):
    """Why the program is not of the sources that are there; empty: it is."""
    path = os.path.join(suite.ROOT, row.program)
    if row.sources != 'vtr':
        why = suite.built.why_not(path)
        return '%s: %s' % (why, row.target) if why else ''
    if os.path.exists(path):
        tree = os.path.join(suite.ROOT, *row.program.split('/')[:2])
        said = subprocess.run(['ninja', '-C', tree, '-n', os.path.relpath(path, tree)],
                              capture_output=True, text=True, check=False)
        if 'no work to do' in said.stdout:
            return ''
    return '%s is not there, or not of the sources that are there now: %s' % (
        row.program, row.target)


def digest(name):
    with open(name, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


class Trace:
    """One server, one load, and what is collected during it."""

    def __init__(self, said):
        self.said = said
        if said.windows:
            suite.take_windows()
        self.row = programs.of_row(said.server, said.scenario, windows=said.windows)
        if said.count_operations:
            self.row = dataclasses.replace(self.row, program=self.row.program + '_counted',
                                           target=self.row.target + '_counted')
        self.program = os.path.join(suite.ROOT, self.row.program)
        self.by = said.by or self.usual()
        self.division = suite.Division(said.division,
                                       suite.one_of_each_core(os.sched_getaffinity(0)))
        self.folder = os.path.abspath(said.folder or os.path.join(
            suite.ROOT, 'build/suite-traces', '-'.join([
                said.server, said.scenario, said.way, *(['windows'] if said.windows else []),
                time.strftime('%Y%m%d-%H%M%S')])))

    def path(self, *names):
        return os.path.join(self.folder, *names)

    def usual(self):
        if self.said.windows:
            return 'uprof'
        with contextlib.suppress(ValueError):
            vtune.vtune_path(None)
            return 'vtune'
        return 'samples'

    def look(self):
        """All that can be known to go wrong before anything starts."""
        said = self.said
        asked = suite_rows.Row(said.scenario, said.scenario, connections=said.connections)
        if why := suite.not_there(said.server, asked, said.way, len(self.division.server)):
            raise suite.Cannot(why)
        if (self.by == 'uprof') != said.windows:
            raise suite.Cannot('uProf sees the servers on Windows alone, and the others those on '
                               'Linux: leave out --with, or change --windows')
        if said.windows and said.server == 'aspnet':
            raise suite.Cannot('uProf has no names for what .NET compiles while it runs. On Linux '
                               'they are there: leave out --windows')
        if said.count_operations and (said.server != 'vtr' or said.windows):
            raise suite.Cannot('--count-operations is for vtr on Linux: only its rings count')
        if said.counters and not said.windows:
            raise suite.Cannot('--counters needs --windows. VTune has cycles and instructions by '
                               'itself, and WSL has no counters')
        if self.by == 'vtune':
            try:
                vtune.vtune_path(None)
            except ValueError as why:
                raise suite.Cannot('\n  '.join([
                    'VTune is not on this computer (%s). Where it is, these are run, with the '
                    "server's number for PID:" % why,
                    *(shlex.join(command) for _, command in vtune.watching(
                        'vtune', 'PID', os.path.basename(self.program), said.seconds,
                        vtune.Path(self.folder, 'profile'))),
                    'Here `--with samples` names the functions too.'])) from None
        if self.by == 'uprof':
            uprof.uprof_path(None)
        if said.counters:
            win_counters.require(win_counters.RUNNER, said.seconds + SLACK, {
                name: win_counters.SETS[name] for name in said.counters})
        # A person's measurement, or another agent's: this would be in its way.
        if lock.held():
            raise suite.Cannot('somebody measures now, and this would be in the way: ' +
                               lock.state())
        if problems := [why for why in (suite.not_built(suite.LOAD), stale(self.row)) if why]:
            raise suite.Cannot('\n  '.join(['this has to be built first:', *problems]))
        if os.path.exists(self.folder) and os.listdir(self.folder):
            raise suite.Cannot('%s has files already: take a new folder' % self.folder)

    def cold(self):
        """Sessions for all the requests that may come, by 60,000 a second on a processor."""
        if self.said.scenario in programs.TECHEMPOWER:
            return database.COLD
        part = 0.2 if self.said.scenario == 'logout' else COLD
        seconds = self.said.warm_up + 30 + (1 + len(self.said.counters)) * self.load_seconds() + (
            0 if self.said.windows else self.load_seconds(calls.seconds_for(self.said.seconds)))
        return max(database.COLD, int(60_000 * part * len(self.division.server) * seconds))

    def load_seconds(self, collecting=None):
        return LEAD + math.ceil(collecting or self.said.seconds) + SLACK

    @contextlib.contextmanager
    def running(self):
        """The databases and the server, with this program on the load tool's processors."""
        speaks = suite.SERVERS[self.said.server].speaks_on(len(self.division.server))
        conformance.without = [way for way in suite_page.WAYS if way not in speaks]
        allowed = os.sched_getaffinity(0)
        os.sched_setaffinity(0, self.division.server)
        try:
            shop = suite.Measured([self.program], self.said.way, self.division, self.cold(),
                                  self.row.postgres)
            shop.settings = self.row.starts_with(len(self.division.server))
            shop.environment = dict(self.row.environment)
            if self.said.server == 'aspnet' and self.by == 'samples':
                # Else what .NET compiles while it runs has no names.
                shop.environment['DOTNET_PerfMapEnabled'] = '1'
            if self.said.count_operations:
                shop.environment[ring_counts.VARIABLE] = self.path('ring-counts')
            try:
                shop.start()
                os.sched_setaffinity(0, self.division.tool)
                yield shop
            finally:
                shop.stop()
        finally:
            os.sched_setaffinity(0, allowed)

    def load(self, shop, name, seconds, *options):
        """Asks the server, and gives what the load tool found."""
        said = self.said
        result = self.path(name + '.json')
        words = ['--scenario', said.scenario, '--connections', str(said.connections),
                 *(['--at-once', str(said.at_once)] if said.at_once > 1 else []),
                 '--threads', str(len(self.division.tool)), '--runs', '1', '--built-elsewhere',
                 '--warm-up', '0', '--seconds', str(seconds), *options, '--result', result]
        with open(self.path(name + '.txt'), 'w', encoding='utf-8') as out:
            try:
                if said.windows:
                    on_windows.call_load(os.path.join(suite.ROOT, suite.LOAD),
                                         self.division.tool,
                                         [*shop.address(said.way), *words], out, seconds + 120)
                else:
                    subprocess.run([os.path.join(suite.ROOT, suite.LOAD),
                                    *shop.address(said.way), *words], stdout=out, stderr=out,
                                   stdin=subprocess.DEVNULL, check=False, timeout=seconds + 120,
                                   preexec_fn=database.ends_with_us(signal.SIGKILL))
            except subprocess.TimeoutExpired:
                raise suite.Cannot('the load tool did not end (%s)' % out.name) from None
        if not os.path.exists(result):
            raise suite.Cannot('the load tool has no result: ' + suite.last_line(out.name))
        load = readable.read(result)['loads'][0]
        if why := suite.ended_or_wrong(load) or suite_page.compare.nothing_answered(load) or (
                '' if load['runs'] or load['missing'] else 'no run ended'):
            raise suite.Cannot('the load is not what was asked for: %s (%s)' % (why, out.name))
        return load

    def rate(self, shop, warm):
        """Requests a second, or None for as many as it can, and how that was found. `warm` is the
        full load before."""
        kind, number = self.said.rate
        if kind != 'share':
            return number, ''
        print('at which rate does it use %d %% of its processors?' % number, flush=True)
        found = self.load(shop, 'search', SEARCH, '--server-cpu', str(number))
        if found['missing']:  # other programs hide it
            rate = max(1, round(warm['runs'][0]['done_in_time'] / self.said.warm_up
                                * number / 100))
            why = ('%d %% of the most that it answered before: the one for %d %% of its '
                   'processors was not found (%s)' % (number, number, found['missing']))
        else:
            rate, why = round(found['asked']['rate']), 'for %d %% of its processors' % number
        print('at %d requests a second, %s' % (rate, why), flush=True)
        return rate, why

    def during(self, shop, name, rate, collect, seconds=None):
        """collect(over)'s answer and the load during which it collected, for the usual time or
        `seconds`; it calls over() when that is done."""
        ended = []
        with concurrent.futures.ThreadPoolExecutor(1) as beside:
            load = beside.submit(self.load, shop, name, self.load_seconds(seconds),
                                 *(['--rate', str(rate)] if rate else []))
            here = os.sched_getaffinity(0)
            # The profiler is not to take the load tool's processors.
            os.sched_setaffinity(0, self.division.databases)
            try:
                time.sleep(LEAD)
                got = collect(lambda: ended.append(load.done()))
            except BaseException:
                print('stopping: the load runs out first, in %d s at most'
                      % self.load_seconds(seconds), file=sys.stderr, flush=True)
                raise
            finally:
                os.sched_setaffinity(0, here)
            found = load.result()
        if ended != [False]:
            raise suite.Cannot('the load ended before the profiler did: this computer is too busy, '
                               'or --seconds too long')
        return got, found

    def pid(self, shop):
        return shop.server.there()[1] if self.said.windows else shop.server.pid

    def profile(self, shop, over):
        """(functions()'s answer, what the system counted of the server meanwhile)."""
        pid, look = self.pid(shop), (
            kernel_side.of_windows if self.said.windows else kernel_side.now)
        counted = ([functools.partial(ring_counts.now, self.path('ring-counts'))]
                   if self.said.count_operations else [])
        looks = [[look(pid), *(count() for count in counted)]]

        def done():
            looks.append([look(pid), *(count() for count in counted)])
            over()
        found = self.functions(shop, done)
        took = kernel_side.between(looks[0][0], looks[1][0])
        if counted:
            took['its rings'] = ring_counts.between(looks[0][1], looks[1][1])
        return found, took

    def by_call(self, shop, rate):
        """What of the page is about the server's system calls, and all that was found."""
        if self.said.windows:
            return [], None
        try:
            known = calls.numbers()
        except calls.CannotName as why:
            return ['not divided by system call: %s' % why], None
        seconds = calls.seconds_for(self.said.seconds)
        print('looking at its system calls, for %d s at most' % seconds, flush=True)
        found, load = self.during(shop, 'calls', rate, functools.partial(
            calls.watch, self.pid(shop), self.said.seconds, known), seconds)
        return calls.lines(found, answered(load), rate is not None), found

    def functions(self, shop, over):
        folder, pid = self.path('profile'), self.pid(shop)
        name, seconds = os.path.basename(self.program), self.said.seconds
        if self.by == 'uprof':
            os.mkdir(folder)
            return uprof.watch(uprof.uprof_path(None), pid, name, seconds, uprof.Path(folder),
                               uprof.default_stage(), over)
        if self.by == 'vtune':
            os.mkdir(folder)
            return vtune.watch(vtune.vtune_path(None), pid, name, seconds, vtune.Path(folder), over)
        try:
            return sampling.watch(pid, seconds, over)
        finally:
            suite.remove('/tmp/perf-%d.map' % pid, '/tmp/perfinfo-%d.map' % pid)

    def count(self, label, over):
        """{counter: count} of the server's threads."""
        saved = uprof.Path(self.path('counters-%s.counts.json' % label))
        with win_counters.recording(win_counters.RUNNER, os.path.basename(self.program),
                                    win_counters.SETS[label], self.said.seconds + SLACK, saved):
            time.sleep(self.said.seconds)
            over()
        return win_counters.totals(saved, uprof.windows_path(os.path.dirname(self.program)))

    def about(self):
        """What was profiled, on what."""
        its = suite.place.of()
        return {**({suite.MACHINE_OF_DATABASES: its.settings()} if its else {}),
                'server': self.said.server, 'scenario': self.said.scenario, 'way': self.said.way,
                'system': 'Windows' if self.said.windows else 'Linux', 'profiler': self.by,
                'program': self.row.program, 'sha256': digest(self.program),
                'arguments': self.row.starts_with(len(self.division.server)),
                'tree': suite.built.checked_out(),
                'processors of the server': self.division.server,
                'processors of the load tool': self.division.tool,
                'processors of the databases': self.division.databases,
                'connections': self.said.connections, 'at once': self.said.at_once,
                'seconds': self.said.seconds, 'warm-up': self.said.warm_up,
                'began': time.strftime('%Y-%m-%d %H:%M:%S'), 'load before': os.getloadavg()[0]}

    def run(self):
        self.look()
        suite.place.take(self.said.databases, self.said.windows)
        os.makedirs(self.folder, exist_ok=True)
        about = self.about()
        print('%s by %s, with %s; %s' % (suite_page.TITLES[self.said.server],
                                         suite_page.WAYS[self.said.way], TOOLS[self.by],
                                         self.division.text()), flush=True)
        with self.running() as shop:
            warm = self.load(shop, 'warm-up', self.said.warm_up)
            rate, about['rate is'] = self.rate(shop, warm)
            about['rate'] = rate
            print('collecting for %d s' % self.said.seconds, flush=True)
            ((times, functions), took), load = self.during(
                shop, 'load', rate, functools.partial(self.profile, shop))
            by_call, about['system calls'] = self.by_call(shop, rate)
            tables = []
            for label in self.said.counters:
                print('counting: %s' % label, flush=True)
                counts, other = self.during(shop, 'counters-' + label, rate,
                                            functools.partial(self.count, label))
                tables.append((label, counts, other))
        about['processor time'], about['the system counted'] = times, took
        kernel = [*kernel_side.lines(took, answered(load)),
                  *(ring_counts.lines(took['its rings'], answered(load) * took['seconds'])
                    if 'its rings' in took else []), *by_call]
        suite.keep_json(self.path('trace.json'), about)
        with open(self.path('functions.csv'), 'w', encoding='utf-8', newline='') as f:
            out = csv.writer(f)
            out.writerow(['Function', 'CPU Time', 'Module'])
            out.writerows((name, '%.4f' % seconds, module) for name, seconds, module in functions)
        text = '\n'.join(page(about, times, functions, kernel, load, tables)) + '\n'
        with open(self.path('page.txt'), 'w', encoding='utf-8') as f:
            f.write(text)
        print('\n%s\nAll of it is in %s' % (text, self.folder))


def short(name):
    """What tells a function from others: C++ writes the arguments of each template into the name,
    and vtr's own name of the function stands behind hundreds of letters."""
    kept = re.sub(r'operator(<=>|<<=?|>>=?|<=?|>=?|->\*?)', lambda found: 'operator' + ''.join(
        {'<': '\1', '>': '\2'}.get(letter, letter) for letter in found[1]), name)
    out, opened = [], []  # of each < that is open, whether what is in it goes
    for letter in kept.replace('->', '-\2'):
        if letter == '>' and opened:
            if opened.pop() and not any(opened):
                out.append('..')
        if not any(opened):
            out.append(letter)
        if letter == '<':
            # Rust's <Type as Trait>::name begins a word; arguments stand behind one.
            opened.append(any(opened) or bool(re.match(r'[\w:]', ''.join(out[-2:-1]))))
    text = ''.join(out).replace('\1', '<').replace('\2', '>')
    text = re.sub(r'(?<=.)\((?!anonymous)[^()]{40,}\)', '(..)', text)
    return text if len(text) <= WIDE else text[:WIDE // 2] + ' ... ' + text[-WIDE // 2:]


def answered(load):
    """Right answers a second."""
    return load['runs'][0]['done_in_time'] / load['asked']['seconds']


def page(about, times, functions, kernel, load, tables):
    """Its lines. `kernel` has those about its part, `tables` (set, counts, the load meanwhile)."""
    whole = sum(seconds for _, seconds, _ in functions)
    lines = ['%s, %s by %s on %s, %s' % (
        suite_page.TITLES[about['server']], about['scenario'], suite_page.WAYS[about['way']],
        about['system'], '%d requests a second' % about['rate'] if about['rate']
        else 'as many requests as it can answer'),
        *(['the rate is ' + about['rate is']] if about['rate is'] else []),
        '%.2f s of processor time in %d s, by %s' % (whole, about['seconds'],
                                                     TOOLS[about['profiler']]), '',
        '   share  seconds  function']
    for name, seconds, module in functions[:TOP]:
        module = module.replace('\\', '/').rpartition('/')[2]
        lines.append('%6.1f %%  %7.3f  %s%s' % (
            100 * seconds / whole, seconds, short(name),
            '' if name.startswith('[') else '  (%s)' % module))
    left = functions[TOP:]
    if left:
        lines.append('%6.1f %%  %7.3f  %d more, in functions.csv' % (
            100 * sum(each[1] for each in left) / whole, sum(each[1] for each in left), len(left)))
    if times.get('lost'):
        lines.append('%d samples were lost' % times['lost'])
    lines += ['', "THE KERNEL'S PART", *kernel]
    lines += ['', 'THE LOAD MEANWHILE, a little longer at both ends', *load['report'].splitlines()]
    for label, counts, other in tables:
        done = other['runs'][0]
        lines += ['', "COUNTED, under the same load once more (%d right answers in %d s; the "
                  'counters ran for about %d s of it)' % (
                      done['right'], other['asked']['seconds'], about['seconds']),
                  *win_counters.table(label, [counts], None)]
    return lines


def main():
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        Trace(asked_for(sys.argv[1:])).run()
        return 0
    except (KeyboardInterrupt, InterruptedError):  # the second one is a profiler's
        print('\nsuite_trace: ended by you', file=sys.stderr)
        return 130
    except (suite.Cannot, database.Missing, readable.Unreadable, sampling.CannotWatch, ValueError,
            OSError, subprocess.SubprocessError) as why:
        print('suite_trace: %s' % why, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
