#!/usr/bin/env python3
"""Tries everything that the suite can measure once, for a second or two each, and says in one table
what works. Its numbers mean nothing: it is for a busy computer, before anybody measures.

  suite_check.py FOLDER                                  # all of it, in under ten minutes
  suite_check.py FOLDER --servers tokio --ways h2,h3     # a part of it
  suite_check.py FOLDER --rows me,buy,connections        # some rows; --list says which there are
  suite_check.py FOLDER --windows                        # servers and load tool on Windows
  suite_check.py FOLDER --hyperv                         # vtr's shop as a machine on Hyper-V

--hyperv adds a column to the table for Windows. How much such a machine computes and holds cannot
be seen from outside, so its cells do not ask for that, and it has none for a share of processors.

A cell works when the load tool got right answers alone, the database has the work that was
answered, P50, P90 and P99 are there, and so are the server's and the databases' processors and
memory. Whether other programs were in the way is not asked, nor how many requests were still under
way at the end. What is there from an earlier run of
the same folder stays in the table, until it is tried again.

The servers run beside each other, each before databases of its own (folders check-SERVER in the
one of database.py, made once). It ends with 0 when every cell works.
"""
import argparse
import concurrent.futures
import contextlib
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import textwrap
import time

import database
import on_hyperv
import readable
import suite
import suite_page

compare = suite_page.compare
WAYS = suite_page.WAYS
SHOP = ('browse', 'browse-login', 'login', 'logout', 'me', 'products', 'product', 'buy', 'orders',
        'order')
WEB = ('plaintext', 'json', 'db', 'queries', 'updates', 'cached-queries', 'fortunes')
SHARES = ','.join(map(str, suite_page.SHARES))
FEW = ('--connections', '32')
PATIENCE = 90  # seconds for one call of the load tool
# What the load tool doubts that is a fault and no busy computer.
FAULTS = ('connections ended with an error', 'the server broke a rule', 'at most ')


class Row:
    """`options` are the load tool's, `on` is how many processors the server has, and `ways` are
    those that it is tried by, for so many `seconds`."""

    def __init__(self, title, *options, on=1, ways=tuple(WAYS), seconds=1):
        self.title, self.options, self.on, self.ways = title, options, on, ways
        self.seconds = seconds


ROWS = {
    **{name: Row(name, '--scenario', name, *FEW) for name in (*SHOP, *WEB)},
    **{name + '-rate': Row(name + ', 200 a second', '--scenario', name, *FEW, '--rate', '200')
       for name in (*SHOP, *WEB) if name != 'login'},
    # `me` asks the databases least: three servers share theirs here, and could not get to 75 %.
    # The search takes half a minute, so it is made once for each version of HTTP.
    'shares': Row('me at %s %%' % SHARES, '--scenario', 'me', *FEW, '--server-cpu', SHARES,
                  ways=('https', 'h2', 'h3')),
    'connections': Row('browse, 2,000 connections', '--scenario', 'browse', '--connections',
                       '2000'),
    'at-once': Row('browse, 32 at once on each', '--scenario', 'browse', '--connections', '8',
                   '--at-once', '32'),
    # The last one of its start: a server may still answer them when the load has gone. The first
    # answer of each takes a slow server on a full processor several seconds.
    'many': Row('20,000 connections (Windows: 10,000)', '--scenario', 'browse',
                '--connections', '20000', ways=('http1', 'h2'), seconds=12),
    'two': Row('browse, 2 processors', '--scenario', 'browse', *FEW, on=2),
    'two-rate': Row('the same, 200 a second', '--scenario', 'browse', *FEW, '--rate', '200', on=2),
}


def take_windows():
    """suite.take_windows(), and the rows as they can be there: Windows has 16,384 ports for
    connections from here, for all programs together."""
    suite.take_windows()
    many = ROWS['many']
    many.options = tuple('10000' if word == '20000' else word for word in many.options)


NOT_CROSSED = textwrap.wrap(
    'Not tried together, since that would take hours: a share of the processors with other calls '
    'than `me`, or without TLS; many connections, many requests at once, or 2 processors with '
    'other calls than `browse`.', 96)


def has_cell(name, row):
    """Of a machine nobody outside sees how full its processor is, and it has one."""
    return name not in suite.MACHINES or (
        ROWS[row].on == 1 and '--server-cpu' not in ROWS[row].options)


def fault_of(file, shares, stores=True, seen=True):
    """Why the numbers in a file of the load tool are not all there or not right; empty: they
    are. `stores`: its requests ask PostgreSQL. `seen`: the server is a program that the load tool
    can look at."""
    needed = [*(['server_share', 'server_memory'] if seen else []),
              *(['databases_share'] if stores else [])]
    loads = file['loads']
    if shares and [load['asked']['server_cpu'] for load in loads] != list(suite_page.SHARES):
        return 'not each share was measured'
    for load in loads:
        if why := suite.ended_or_wrong(load) or load['missing']:
            return why
        found = [doubt for doubt in load['doubts'] if doubt.startswith(FAULTS)]
        if load['failed'] or found:
            return '; '.join(found or load['doubts']) or 'a failure without a reason'
        if not load['runs']:
            return 'no run ended'
        for run in load['runs']:
            if not run['right']:
                return 'no answer'
            if any(compare.within(run['latency'], place) is None for place in (500, 900, 990)):
                return 'no P50, P90 and P99'
            for what in needed:
                if run.get(what) is None:
                    return 'the load tool does not say: ' + what.replace('_', ' ')
    return ''


def why_none(name):
    """What the load tool complained of, by the file with all that it said."""
    with open(name, encoding='utf-8', errors='replace') as f:
        lines = re.sub(r'\d+\.\d+\.\d+\.\d+:\d+', 'it', f.read()).splitlines()  # equals are one so
    return next((line[len('load: '):] for line in lines if line.startswith('load: ')),
                lines[-1] if lines else 'the load tool said nothing')


def lanes(there):
    """For each server that runs beside the others: two processors of its own, the second one the
    load tool's too; and those of all databases."""
    if len(there) < 4:
        raise suite.Cannot('this shell may use %d cores, and it takes 4' % len(there))
    many = min(len(suite.SERVERS), (len(there) - 2) // 2)
    return [there[2 * i:2 * i + 2] for i in range(many)], there[2 * many:]


class Lane:
    """What a server's processors are for a start on `on` of them (as suite.Division)."""

    def __init__(self, own, stores, on):
        self.server, self.tool, self.databases = own[:on], own[1:], stores


def bench_of(name):
    """A folder for database.py that no other program waits for, beside the usual one: the same
    programs, and a cluster of its own."""
    root = database.folder()
    own = os.path.join(root, 'check-' + name)
    os.makedirs(own, exist_ok=True)
    with contextlib.suppress(FileExistsError):
        os.symlink(os.path.join(root, 'debs'), os.path.join(own, 'debs'))
    return own


def cells_file(folder, name, windows):
    """One folder can have both systems."""
    return os.path.join(folder, 'cells-%s%s.json' % ('windows-' if windows else '', name))


class Part:
    """One server's cells, in a process of its own: it binds itself to processors, and the
    databases' folder is in its environment."""

    def __init__(self, folder, name, program, own, stores):
        self.folder, self.name, self.own, self.stores = folder, name, own, stores
        self.made = suite.Suite(folder, Lane(own, stores, 1), [name], [], 1, {name: program}, [])
        self.file = cells_file(folder, name, self.made.on_windows)
        self.cells = suite.read_json(self.file) or {}

    def note(self, row, way, why):
        self.cells['%s %s' % (row, way)] = why
        suite.keep_json(self.file, self.cells)

    def cell(self, shop, row, way):
        """Why it does not work; empty: it does."""
        base = os.path.join(self.folder, '%s%s-%s-%s' % (
            'windows-' if self.made.on_windows else '', self.name, row, way))
        suite.remove(base + '.json')
        with open(base + '.txt', 'w', encoding='utf-8') as said:
            try:
                self.made.call_load(shop, way, said, [
                    *ROWS[row].options, '--runs', '1', '--threads', '1', '--warm-up', '0',
                    '--seconds', str(ROWS[row].seconds), '--built-elsewhere',
                    '--result', base + '.json'], PATIENCE)
            except subprocess.TimeoutExpired:
                return 'the load tool did not end within %d s' % PATIENCE
        if not os.path.exists(base + '.json'):
            return why_none(base + '.txt')
        stores = ROWS[row].options[1] not in ('plaintext', 'json', 'cached-queries')
        try:
            return fault_of(readable.read(base + '.json'), '--server-cpu' in ROWS[row].options,
                            stores, seen=self.name not in suite.MACHINES)
        except readable.Unreadable as why:
            return str(why)

    def start(self, on, cells):
        """One start of the server, and these cells; those are left that it ended before."""
        self.made.division = Lane(self.own, self.stores, on)
        with self.made.running(self.name) as shop:
            while cells:
                row, way = cells.pop(0)
                why = self.cell(shop, row, way)
                if why and '--server-cpu' in ROWS[row].options and shop.server.poll() is None:
                    why = self.cell(shop, row, way)  # other programs can hide the rate
                if shop.server.poll() is not None:
                    self.note(row, way, 'the server ended: ' + (why or 'after its last answer'))
                    return
                if not why and self.made.strayed(shop):
                    why = 'a thread of the server left its processors'
                self.note(row, way, why)

    def run(self, rows, ways):
        speaks = suite.SERVERS[self.name].speaks
        asked = [(row, way) for row in ROWS if row in rows for way in ways
                 if way in ROWS[row].ways and has_cell(self.name, row)]
        for row, way in asked:
            if way not in speaks:
                self.note(row, way, "%s's shop does not speak %s yet" % (
                    suite_page.TITLES[self.name], WAYS[way]))
        for on in (1, 2):
            left = [(row, way) for row, way in asked if ROWS[row].on == on and way in speaks]
            while left:
                many = len(left)
                try:
                    self.start(on, left)
                except database.Missing as why:
                    if len(left) < many:
                        raise
                    for row, way in left:
                        self.note(row, way, 'it did not start: ' + str(why).splitlines()[0])
                    break


def table_of(cells, servers, rows, ways):
    """The page's lines, and whether all works. `cells` is {server: {'ROW WAY': why not}}."""
    whys = []

    def text(name, row, way):
        if way not in ROWS[row].ways or not has_cell(name, row):
            return '-'
        why = cells[name].get('%s %s' % (row, way))
        if not why:
            return '?' if why is None else 'ok'
        if (name, why) not in whys:
            whys.append((name, why))
        return '%d)' % (whys.index((name, why)) + 1)

    lines = [[ROWS[row].title, *(text(name, row, way) for name in servers for way in ways)]
             for row in rows]
    each = [cell for line in lines for cell in line[1:] if cell != '-']
    wide = max(len(line[0]) for line in lines)
    column = max(5, *map(len, ways)) + 1
    group = len(ways) * column
    out = ['WHAT WORKS: %d of %d cells. ok: right answers alone, the database has the work, and '
           'P50, P90, P99,' % (each.count('ok'), len(each)),
           'processors and memory are there. ?: not tried yet. -: no cell. The numbers themselves '
           'mean nothing.', *NOT_CROSSED, '',
           ' ' * wide + ''.join(' |' + suite_page.TITLES[name].center(group) for name in servers),
           ' ' * wide + ''.join(' |' + ''.join(way.rjust(column) for way in ways)
                                for _ in servers)]
    for line in lines:
        out.append(line[0].ljust(wide) + ''.join(
            ' |' + ''.join(cell.rjust(column)
                           for cell in line[1 + i * len(ways):1 + (i + 1) * len(ways)])
            for i in range(len(servers))))
    if whys:
        out.append('')
        out += ['%d) %s: %s' % (i + 1, suite_page.TITLES[name], why)
                for i, (name, why) in enumerate(whys)]
    if suite.MACHINES[0] in servers:
        out += ['', suite.on_hyperv.PLACED]
    return out, all(cell == 'ok' for cell in each)


def tables_of(folder, windows, machine=None):
    """A table for each system that the folder has or was asked for now, and whether all works in
    that one; with the name of a `machine`, whether all does in its column. A machine has one in
    Windows' table when it was tried, and is alone there when nothing else was."""
    out, good = [], False
    programs = [name for name in suite.SERVERS if name not in suite.MACHINES]
    for there in (False, True):
        cells = {name: suite.read_json(cells_file(folder, name, there)) or {}
                 for name in [*programs, *(suite.MACHINES if there else ())]}
        others = not machine or any(cells[name] for name in programs)
        servers = [name for name in cells
                   if cells[name] or name == machine or name in programs and others]
        if there != windows and not any(cells.values()):
            continue
        out += ['', 'ON WINDOWS', ''] if there else ['ON LINUX', '']
        out += table_of(cells, servers, list(ROWS), list(WAYS))[0]
        if there == windows:
            good = table_of(cells, [machine] if machine else programs, list(ROWS), list(WAYS))[1]
    return out, good


def words_of(said, name, i):
    """The command of one part."""
    return [sys.executable, os.path.abspath(__file__), said.folder, '--part', name, '--lane',
            str(i), '--ways', said.ways, '--rows', said.rows,
            *(['--windows'] if said.windows else []), *(['--hyperv'] if said.hyperv else []),
            *(['--machine', said.machine] if said.machine else []),
            *(word for each in said.program for word in ('--program', each))]


def run_parts(said, servers, many):
    """All servers, as many beside each other as there are lanes."""
    free = list(range(many))

    def one(name):
        i = free.pop()
        try:
            with open(os.path.join(said.folder, 'part-%s.txt' % name), 'w',
                      encoding='utf-8') as out:
                began = time.monotonic()
                code = subprocess.run(
                    words_of(said, name, i), stdout=out, stderr=out, stdin=subprocess.DEVNULL,
                    env={**os.environ, 'VTR_BENCH': bench_of(name)}, check=False).returncode
            print('%s: %.0f s%s' % (
                suite_page.TITLES[name], time.monotonic() - began, '' if code == 0 else
                ', and it broke off: ' + suite.last_line(out.name)), flush=True)
            return code == 0
        finally:
            free.append(i)
    with concurrent.futures.ThreadPoolExecutor(many) as together:
        return all(list(together.map(one, servers)))


def main():
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', metavar='FOLDER')
    parser.add_argument('--servers', default=','.join(suite.SERVERS))
    parser.add_argument('--ways', default=','.join(WAYS))
    parser.add_argument('--rows', default=','.join(ROWS))
    parser.add_argument('--windows', action='store_true',
                        help='the servers and the load tool are programs of Windows')
    machines = parser.add_mutually_exclusive_group()
    machines.add_argument('--hyperv', action='store_true',
                          help="vtr's shop as a machine on Hyper-V, and the load tool on Windows")
    machines.add_argument('--machine', metavar='COMMAND',
                          help='the same with a machine that this command starts in WSL, as '
                               'servers/vtr/image.py does')
    parser.add_argument('--list', action='store_true')
    parser.add_argument('--program', action='append', default=[], metavar='SERVER=PATH')
    parser.add_argument('--part', help=argparse.SUPPRESS)
    parser.add_argument('--lane', type=int, help=argparse.SUPPRESS)
    said = parser.parse_args()
    machine = None
    if said.windows or said.hyperv or said.machine:
        said.windows = True
        take_windows()
    if said.hyperv or said.machine:
        said.servers = machine = suite.take_machine(shlex.split(said.machine or ''))
    if said.list:
        print('\n'.join('%-22s %s' % (name, row.title) for name, row in ROWS.items()))
        return 0
    said.folder = os.path.abspath(said.folder)
    servers = suite.names_of(said.servers, suite.SERVERS, 'servers')
    ways, rows = (suite.names_of(said.ways, WAYS, 'ways'), suite.names_of(said.rows, ROWS, 'rows'))
    own, stores = lanes(suite.one_of_each_core(os.sched_getaffinity(0)))
    if said.part:
        program = os.path.join(suite.ROOT, suite.SERVERS[said.part].program)
        for each in said.program:
            if each.startswith(said.part + '='):
                program = os.path.abspath(each.partition('=')[2])
        Part(said.folder, said.part, program, own[said.lane], stores).run(rows, ways)
        return 0
    for program in (suite.LOAD, *([on_hyperv.IMAGE] if said.hyperv else [])):
        if why := suite.not_built(program):
            raise suite.Cannot(why)
    if shutil.disk_usage(suite.ROOT).free < suite.ROOM:
        raise suite.Cannot('there are less than 5 GB of room on the disk')
    os.makedirs(said.folder, exist_ok=True)
    began = time.monotonic()
    whole = run_parts(said, servers, len(own))
    lines, good = tables_of(said.folder, said.windows, machine)
    text = '\n'.join([*lines, '', 'This run took %.1f minutes.' % (
        (time.monotonic() - began) / 60)]) + '\n'
    with open(os.path.join(said.folder, 'page.txt'), 'w', encoding='utf-8') as f:
        f.write(text)
    print('\n%s\nThe page is in %s.' % (text, os.path.join(said.folder, 'page.txt')))
    return 0 if good and whole else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (suite.Cannot, database.Missing, readable.Unreadable) as why_not:
        print('suite_check: %s' % why_not, file=sys.stderr)
        sys.exit(2)
    except KeyboardInterrupt:
        print('\nsuite_check: ended by you. The same command begins again.', file=sys.stderr)
        sys.exit(130)
