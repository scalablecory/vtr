#!/usr/bin/env python3
"""Runs each of the suite's servers for many minutes and says which became slower, kept more and
more memory, stood still, ended or filled the disk.

  suite_long.py FOLDER                    # 20 minutes of each server by HTTPS, at full load
  suite_long.py FOLDER --seconds 3600 --servers tokio
  suite_long.py FOLDER --try              # a minute of each: whether it works, on a busy computer

One run finds a slowdown now and then where there is none. So a server with a doubt runs once more
at the end, on a fresh database, and the page says "in both runs" or "once in two runs". The other
options, and what a folder is, are as in suite.py.

It ends with 0 when each server ran to the end and has no doubt that came in both of its runs.

A run ends early when a disk has less than 3 GB left. What the databases of the last run hold stays
on the disk until the next start of any part of the suite.
"""
import os
import re
import shutil
import sys

import consumed
import suite
import suite_page

compare = suite_page.compare
SECONDS, TRIAL = 1200, 60
LEAST_SECONDS = 20  # a shorter run of the load tool has no course
WINDOWS = '/mnt/c'  # its disk holds that of WSL, as a file that grows and never gets smaller
SLOWER = 'the answers became slower'
BUSY = 'the computer was busy'
MEMORY = "the server's memory still grew"
STOOD = 'hardly an answer'
# What load/course.cpp doubts of a long run.
DOUBTS = (SLOWER, BUSY, MEMORY, "the server's open files still grew",
          "the server's threads still grew", STOOD)
# What it doubts of itself, the databases or the computer (load/report.cpp): told, and no fault of
# the server's. Whatever is neither here nor above is one.
NOTED = ('not warmed up', 'a thread of the server was full', 'the server stood in line',
         'the tool stood in line', 'the databases were full', 'the tool was full',
         'the tool was busy', 'the tool was late', 'the tool stood still',
         'the tool lost datagrams')
WAITED = 'the server stood in line', 'the tool stood in line'  # behind other programs
SECOND = 1_000_000_000  # ns: how late an answer of a shop's page is one that nobody waited for
LATE = 'answers came after more than a second'
# In bytes, over the second half of a run, in which memcached may still fill its 256 MiB.
STORES, STORES_GROW = "the databases' memory still grew", 300_000_000
# What a run takes of the disk: the data and PostgreSQL's log of changes (max_wal_size), each
# session that no cache has, and each order, one of 20 requests, as a run of 3 minutes had it.
FIXED, COLD_BYTES, ORDERS, ORDER_BYTES = 5_000_000_000, 153, 0.05, 280
LOST = ('the load tool lost sight of the server: it ended and was started again, or another '
        'program answered')


def of_the_load(load):
    """The doubts of a run by its numbers, which the load tool does not name."""
    run, course, out = load['runs'][0], load['runs'][0]['course'], []
    its = run['latency']
    if sum(count for up_to, count in zip(its['up_to_ns'], its['counts'], strict=True)
           if min(up_to, its['most_ns']) > SECOND):
        out.append(LATE)
    if run.get('server_share') is None or any(
            piece.get('server_memory') is None for piece in course):
        out.append(LOST)
    held = [piece.get('databases_memory') for piece in course]
    if held and None not in held and held[-1] - held[len(held) // 2] > STORES_GROW:
        out.append(STORES)
    return out


def doubts_of(start):
    """What speaks against the server in a run: of DOUBTS those that the load tool has, all else
    that it doubts but for NOTED, and what the numbers and the disks show; of a run that failed,
    that alone. A number at a doubt's beginning is left out, so that both runs say the same."""
    if start['failed']:
        return ['it FAILED: ' + start['failed']]
    (file,) = start['rows'].values()
    load, out = file['loads'][0], []
    for each in load['doubts']:
        if not each.startswith(NOTED):
            out.append(next((doubt for doubt in DOUBTS if each.startswith(doubt)),
                            re.sub(r'^[\d,]+ ', 'requests: ', each)))
    out += of_the_load(load) + (consumed.found_in(start['disk']) if start.get('disk') else [])
    if any(each.startswith(WAITED) for each in load['doubts']):  # so nobody knows whose they are
        out = [BUSY if each in (STOOD, LATE) else each for each in out]
    return list(dict.fromkeys(out))


def said_of(starts):
    """The sentences on one server, by its one run or by both; and whether it is without fault as
    far as they show."""
    found = [doubts_of(start) for start in starts]
    every = list(dict.fromkeys(doubt for each in found for doubt in each))
    out, good = [], True
    for doubt in every:
        if doubt == BUSY:
            continue
        count = sum(doubt in each for each in found)
        if len(starts) == 1:
            out.append('%s, in its one run. It is not repeated yet, so that may be chance: the '
                       'same command goes on.' % doubt)
            good = False
        elif count == 2:
            out.append('%s, IN BOTH RUNS.%s' % (
                doubt, ' That can also be a server that fills its pools: a longer run tells.'
                if doubt == MEMORY else ''))
            good = False
        elif doubt in (SLOWER, STOOD, LATE) and any(BUSY in each for each in found):
            out.append('%s once, and in the other run the computer was busy: that does not tell '
                       'whose it is.' % doubt)
            good = False
        else:
            out.append('%s, once in two runs: the other one did not show it.' % doubt)
            good = good and not doubt.startswith('it FAILED')
    busy = sum(BUSY in each for each in found)
    if busy == len(starts):
        out.append('other programs had its processors%s, so nobody knows whether it became '
                   'slower or stood still.' % (' in both runs' if busy == 2 else ''))
        good = False
    return out or ['nothing was found against it.'], good


def tried(start):
    """said_of() of a trial."""
    found = doubts_of(start)
    if start['failed']:
        return found, False
    return ['it ran to the end.' + (' Of so short a run these mean nothing: %s.' % '; '.join(found)
                                    if found else '')], True


def lines_of(kept, seconds, row):
    """The page, and whether each server is without fault."""
    out, numbers, whole = [], [], True
    if kept.trial:
        out = ['A TRIAL (--try), to see whether everything works: its numbers mean nothing, and '
               'nobody asked whether the servers do what the contract says.', '']
    for name in kept.servers:
        title = suite_page.TITLES[name]
        why = next((kept.without[key] for key in ((name, None), (name, row))
                    if key in kept.without), '')
        starts = [start for start in kept.starts[name] if start]
        if why or not starts:
            out.append('%s was not measured: %s.' % (
                title, why or 'the same command goes on'))
            whole = False
            continue
        said, good = tried(starts[0]) if kept.trial else said_of(starts)
        whole = whole and good
        out += ['%s: %s' % (title, each) for each in said]
        for i, start in enumerate(starts):
            numbers.append(['%s, run %d' % (title, i + 1), *numbers_of(start)])
    if not kept.trial:
        out += suite_page.still_faster(kept)
    out += suite_page.plain_settings(kept)
    out += ['', '(`browse` by %s at full load, %d connections, %s of each run, %s.)' % (
        suite_page.WAYS[row], kept.connections, length_text(seconds),
        'a fresh server and a fresh database for each')]
    if numbers:
        out += ['', *suite_page.table(['', 'requests a second', 'P50', 'P99', 'longest', 'memory',
                                       'open files', "databases' memory"], *numbers)]
    out += ['', 'How each run went from piece to piece, and how small a change may have gone '
            'unseen in it, stands in FOLDER/SERVER-RUN-%s.txt.' % row]
    runs = [('%s, run %d' % (suite_page.TITLES[name], i + 1), start) for name in kept.servers
            for i, start in enumerate(kept.starts[name]) if start]
    for run, start in runs:
        if start.get('disk'):
            out += ['', '%s: %s.' % (run, consumed.told_of(start['disk'], compare.size_text))]
    for run, start in runs:
        if noted := [each for file in start['rows'].values() for each in file['loads'][0]['doubts']
                     if each.startswith(NOTED)]:
            out += ['', '%s, which says nothing against the server: %s.' % (
                run, '; '.join(noted))]
    busy = ['%s: %s' % (run, start['busy']) for run, start in runs if start['busy']]
    if busy:
        out += ['', 'Other programs computed before these runs: %s.' % '; '.join(busy)]
    return [*out, '', kept.division, *suite_page.warm_ups(kept), *suite_page.programs(kept),
            *kept.said], whole


def length_text(seconds):
    return '%d minutes' % (seconds // 60) if seconds % 60 == 0 and seconds >= 120 else (
        '%d seconds' % seconds)


def numbers_of(start):
    """Its requests a second, its times, and what it held at the first piece's end and at last."""
    file = next(iter(start['rows'].values()), None)
    if file is None or not file['loads'][0]['runs']:
        return ['it did not end', '', '', '', '', '', '']
    load = file['loads'][0]
    its, course = compare.Side([load]), load['runs'][0]['course']
    out = [compare.rate_text(its.rates()[0]) if its.rates() else 'none in time']
    for place in (500, 990):
        times, longer, why = its.times(place)
        out.append(why or ('> ' if longer else '') + compare.time_text(times[0]))
    out.append(compare.time_text(load['runs'][0]['latency']['most_ns']))
    for name, text in (('server_memory', compare.size_text), ('server_files', str),
                       ('databases_memory', compare.size_text)):
        ends = [each.get(name) for each in (*course[:1], *course[-1:])]
        out.append('-' if None in ends or not ends else '%s to %s' % tuple(map(text, ends)))
    return out


class Long(suite.Suite):
    """A folder of long runs: one row for a start, one start for each server, and a second one for
    a server with a doubt."""
    most = 2  # starts of a server

    def __init__(self, way, seconds, **more):
        super().__init__(ways=[way], starts=self.most, **more)
        self.seconds = seconds
        # And a minute and a half for the warm-up: a server that takes longer to become as fast as
        # it is, is not one of the fastest.
        self.cold = round(self.row.cold * self.row.fastest * len(self.division.server)
                          * (seconds + 90))

    def cold_of(self, names):
        return self.cold

    def look(self):
        super().look()
        for disk in filter(os.path.isdir, (suite.database.folder(), WINDOWS)):
            if (free := shutil.disk_usage(disk).free) < self.room():
                raise suite.Cannot('the longest run can take %s of the disk and has to leave %s, '
                                   'and %s has %s' % (*map(compare.size_text, (
                                       self.room() - consumed.LEAST_FREE, consumed.LEAST_FREE)),
                                       disk, compare.size_text(free)))

    def room(self):
        """The bytes that a disk needs before a run of the fastest server that we know."""
        orders = ORDERS * self.row.fastest * len(self.division.server) * self.seconds
        return consumed.LEAST_FREE + FIXED + self.cold * COLD_BYTES + orders * ORDER_BYTES

    def settings(self):
        return {**super().settings(), 'seconds': [suite.SHORT_WARM_UP, self.seconds]}

    def seconds_of(self, rate):
        return self.seconds

    def minutes(self, names):
        # A minute and a half of warm-up in the mean, and two starts at most.
        return self.starts * len(names) * (
            self.seconds + 30 + 90 + self.cold * suite.SESSION) / 60

    def rates_of(self, name):
        return {}

    def one_row(self, name, shop, file, way, rate):
        watch = self.watch_of(shop)
        watch.start(self.settles + self.seconds)
        try:
            why = super().one_row(name, shop, file, way, rate)
        finally:
            seen = watch.stop()
        suite.keep_json(self.disk_of(file), seen)
        return seen['why'] or why

    def watch_of(self, shop):
        """It looks at the disks of a run and ends the server when one is nearly full. The disk of
        a machine of the databases is not among them: nothing else is on it, and when it is full
        the run ends and says so (there.py)."""
        disks = {} if suite.place.of() else {"the databases' disk": shop.data.cluster}
        if os.stat(self.folder).st_dev not in [os.stat(its).st_dev for its in disks.values()]:
            disks['the disk of FOLDER'] = self.folder
        if os.path.isdir(WINDOWS):
            disks["Windows' disk"] = WINDOWS

        def written():
            return (consumed.written_on_windows(shop.server.there()[1]) if self.on_windows else
                    consumed.written_by(shop.server.pid)) if shop.server.poll() is None else None
        return consumed.Watch(
            shop.data.takes, disks,
            lambda: list(map(int, shop.data.sql(consumed.TABLES).split('|'))), written,
            shop.server.kill)

    def disk_of(self, file):
        return self.path('disk-%s.json' % os.path.basename(file))

    def start_of(self, name, turn):
        its = super().start_of(name, turn)
        return its and {**its, 'disk': suite.read_json(
            self.disk_of('%s-%s' % (self.base(name, turn), self.ways[0])))}

    def doubted(self, name):
        start = self.start_of(name, 0)
        return start is not None and bool(doubts_of(start))

    def measure(self, rows):
        self.one_turn(0, rows)
        again = {name: its for name, its in rows.items() if self.doubted(name)}
        if again:
            print('Once more, to see whether it comes again: %s.' % ', '.join(
                suite_page.TITLES[name] for name in again), flush=True)
        self.one_turn(1, again)

    def whole(self):
        kept = suite.read_json(self.path('suite.json')) or {}
        return self.settings().items() <= kept.items() and all(
            self.start_of(name, 0) and (self.start_of(name, 1) or not self.doubted(name))
            for name in self.servers)

    def write_page(self):
        lines, good = lines_of(self.kept(), self.seconds, self.ways[0])
        text = '\n'.join(lines) + '\n'
        with open(self.path('page.txt'), 'w', encoding='utf-8') as f:
            f.write(text)
        print('\n%s\nThe page is in %s.' % (text, self.path('page.txt')))
        return good


class LongTrial(Long, suite.Trial):
    """One start of each server on the same path. A doubt is on the page and is no fault: a minute
    on a busy computer has some by chance."""
    most = 1
    measure = suite.Trial.measure
    whole = suite.Suite.whole

    def minutes(self, names):
        return len(names) * (self.seconds + 30 + self.piece + self.cold * suite.SESSION) / 60


def asked_for(words):
    parser = suite.options_of(__doc__)
    parser.add_argument('--way', default='https', choices=suite_page.WAYS)
    parser.add_argument('--seconds', type=int)
    parser.add_argument('--try', action='store_true', dest='trial',
                        help='one run of a minute: whether it works')
    said = parser.parse_args(words)
    seconds = said.seconds if said.seconds is not None else TRIAL if said.trial else SECONDS
    if seconds < LEAST_SECONDS:
        raise suite.Cannot('--seconds takes %d or more' % LEAST_SECONDS)
    suite.on_windows.beside.at_normal_priority = said.windows and not said.trial
    return (LongTrial if said.trial else Long)(said.way, seconds, **suite.made_of(said))


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
