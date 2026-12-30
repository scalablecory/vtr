#!/usr/bin/env python3
"""Runs each of the suite's servers for many minutes and says which became slower, kept more and
more memory, stood still or ended.

  suite_long.py FOLDER                    # 20 minutes of each server by HTTPS, at full load
  suite_long.py FOLDER --seconds 3600 --servers tokio
  suite_long.py FOLDER --try              # a minute of each: whether it works, on a busy computer

One run finds a slowdown now and then where there is none. So a server with a doubt runs once more
at the end, on a fresh database, and the page says "in both runs" or "once in two runs". The other
options, and what a folder is, are as in suite.py.

It ends with 0 when each server ran to the end and has no doubt that came in both of its runs.
"""
import sys

import suite
import suite_page

compare = suite_page.compare
SECONDS, TRIAL = 1200, 60
LEAST_SECONDS = 20  # a shorter run of the load tool has no course
SLOWER = 'the answers became slower'
BUSY = 'the computer was busy'
MEMORY = "the server's memory still grew"
STOOD = 'hardly an answer'
# What load/course.cpp doubts of a long run.
DOUBTS = (SLOWER, BUSY, MEMORY, "the server's open files still grew",
          "the server's threads still grew", STOOD)


def doubts_of(start):
    """What the load tool doubts of the run's course, each as one of DOUBTS; of a run that failed,
    that alone."""
    if start['failed']:
        return ['it FAILED: ' + start['failed']]
    (file,) = start['rows'].values()
    found = file['loads'][0]['doubts']
    return [doubt for doubt in DOUBTS if any(each.startswith(doubt) for each in found)]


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
        elif doubt == SLOWER and any(BUSY in each for each in found):
            out.append('%s once, and in the other run the computer was busy: that does not tell '
                       'whose it is.' % doubt)
            good = False
        else:
            out.append('%s, once in two runs: the other one did not show it.' % doubt)
            good = good and not doubt.startswith('it FAILED')
    busy = sum(BUSY in each for each in found)
    if busy == len(starts):
        out.append('other programs had its processors%s, so nobody knows whether it became '
                   'slower.' % (' in both runs' if busy == 2 else ''))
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
        out += ['', *suite_page.table(['', 'requests a second', 'P50', 'P99', 'memory',
                                       'open files'], *numbers)]
    out += ['', 'How each run went from piece to piece, and how small a change may have gone '
            'unseen in it, stands in FOLDER/SERVER-RUN-%s.txt.' % row]
    busy = ['%s, run %d: %s' % (suite_page.TITLES[name], i + 1, start['busy'])
            for name in kept.servers for i, start in enumerate(kept.starts[name])
            if start and start['busy']]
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
        return ['it did not end', '', '', '', '']
    load = file['loads'][0]
    its, course = compare.Side([load]), load['runs'][0]['course']
    out = [compare.rate_text(its.rates()[0])]
    for place in (500, 990):
        times, longer, why = its.times(place)
        out.append(why or ('> ' if longer else '') + compare.time_text(times[0]))
    if not course or course[0].get('server_memory') is None:
        return [*out, '-', '-']
    first, last = course[0], course[-1]
    return [*out, '%s to %s' % tuple(compare.size_text(each['server_memory'])
                                     for each in (first, last)),
            '%d to %d' % (first['server_files'], last['server_files'])]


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
