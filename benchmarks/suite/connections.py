#!/usr/bin/env python3
"""Looks for the settings with which each server of the suite is fastest: above all, how many
connections to PostgreSQL it should have. suite.py --settings FOLDER/settings.json measures with
them, on the same division of the processors.

  connections.py FOLDER [--division 1/2/4] [--servers vtr,tokio,aspnet] [--try]

It is done in the same way for each server, by the usual load without a rate (`browse`, HTTP/1.1,
64 connections). Each start of a server has fresh databases.

1. Each setting of the list below gets one start.
2. The three best get another, in the opposite order, but for those that were far behind.
3. The best two of these, and the best one with what is only for some servers, get four runs more
   each: two starts in turns with two runs. What is only for some is Tokio on one thread when it has
   one processor, and .NET's collector with all its heaps when it has more. The setting with the
   most requests a second in these runs is the server's.

After the runs of step 3 each start gets a load at half of the server's rate. When another setting
of that step has a clearly lower P99 there, settings.json has a note of it for the page.

The same command goes on in a folder that was begun. Keep the computer quiet, as for suite.py.
--try is for this program itself: two settings of each server and one start at the end.
It ends with 0 when each server has its settings, and with 1 when one has none or other programs
had the load tool's processors in a start. The same command then makes such starts again.
"""
import contextlib
import os
import statistics
import sys
import time

import suite  # first: it says where lock is
import compare
import database
import lock
import readable

WARM_UP, SHORT_WARM_UP, SECONDS = 15, 3, 6
START = 9  # seconds for the start and end of a server and its databases, about
KEPT = 3  # settings that get a second start, when they reach
NEAR = 0.85  # of the best one's rate
STARTS, RUNS = 2, 2  # at the end
CLEARLY = 0.8  # of the P99 that the fastest setting has


def most(connections, lent=None):
    return ('--connections', str(connections), *(('--lent', str(lent)) if lent else ()))


# At most 100 (contract.md). Npgsql gives a connection to one statement at a time, so few make the
# 64 requests wait. Tokio's server has some of its connections for who writes.
SETTINGS = {'vtr': [most(n) for n in (4, 8, 16, 32, 64, 100)],
            'tokio': [most(n, n // part) for n in (4, 8, 16, 32, 64, 100) for part in (4, 2)],
            'aspnet': [most(n) for n in (8, 16, 32, 64, 100)]}
NOTHING = ((), ())


def tried_last(name, processors):
    """More arguments, and more for the environment as pairs."""
    if name == 'tokio' and processors == 1:
        return ('--current-thread',), ()
    if name == 'aspnet' and processors > 1:
        return (), (('DOTNET_GCDynamicAdaptationMode', '0'),)
    return NOTHING


def text(setting):
    arguments, environment = setting
    return ' '.join([*arguments, *('%s=%s' % one for one in environment)])


def by_rate(rates):
    """{setting: its rates} -> the settings, the fastest first."""
    return sorted(rates, key=lambda setting: -statistics.mean(rates[setting]))


def near(rates):
    """The settings that get a second start: two at least, or there is nothing to choose from."""
    order = by_rate(rates)
    least = NEAR * statistics.mean(rates[order[0]])
    return [setting for place, setting in enumerate(order[:KEPT])
            if place < 2 or statistics.mean(rates[setting]) >= least]


def note_of(chosen, late, rate):
    """`late` has the P99 of each start in ns, {setting: [ns]}, at `rate`."""
    other = min(late, key=lambda setting: statistics.mean(late[setting]))
    its, best = late[chosen], late[other]
    if max(best) >= min(its) or statistics.mean(best) > CLEARLY * statistics.mean(its):
        return ''
    return ('At %s requests a second, half of what it can do, its P99 is %s with these settings '
            'and %s with %s, which answers fewer requests a second at full load.' % (
                compare.rate_text(rate), compare.time_text(statistics.mean(its)),
                compare.time_text(statistics.mean(best)), text(other)))


class Sweep:
    """`base` is a suite.Suite: its folder, division, programs and load tool."""

    def __init__(self, base, short=False):
        self.base, self.names, self.short = base, base.servers, short
        self.settings = {name: [(each, ()) for each in SETTINGS[name][:2 if short else None]]
                         for name in self.names}
        self.starts = 1 if short else STARTS
        self.done, self.busy = 0, []  # starts, and the results of those on a busy computer

    def tried_last(self, name):
        return tried_last(name, len(self.base.division.server))

    def minutes(self):
        """At most, about, when nothing is there yet."""
        one = START + WARM_UP + SECONDS + 2
        last = START + WARM_UP + RUNS * (SECONDS + 1) + SHORT_WARM_UP + SECONDS + 3
        seconds = 0
        for name in self.names:
            count = len(self.settings[name])
            finals = 2 + (self.tried_last(name) != NOTHING)
            seconds += (count + min(count, KEPT)) * one + finals * self.starts * last
        return seconds / 60

    def results(self, name, setting, which, loads):
        """One start with some loads, each a list of the load tool's options. Their results; what
        is there is not measured again."""
        files = [self.base.path('%s %s, %s, load %d' % (name, text(setting), which, n + 1))
                 for n in range(len(loads))]
        if not all(os.path.exists(file + '.json') for file in files):
            suite.remove(*(file + '.json' for file in files))
            self.base.given[name] = {'arguments': list(setting[0]),
                                     'environment': dict(setting[1])}
            with self.base.running(name) as shop:
                for file, options in zip(files, loads, strict=True):
                    with open(file + '.txt', 'w', encoding='utf-8') as said:
                        self.base.ask(name, shop, 'http1', said, *options, '--seconds',
                                      str(SECONDS), '--result', file + '.json')
                    self.check(name, setting, file)
        found = [self.check(name, setting, file) for file in files]
        self.done += 1
        # The tool has its processors for itself, so other programs were on them.
        if any('the tool stood in line' in load['doubts'] for load in found):
            self.busy.append([file + '.json' for file in files])
        return found

    @staticmethod
    def check(name, setting, file):
        if not os.path.exists(file + '.json'):
            raise suite.Cannot('%s with %s: there was no result: %s' % (
                name, text(setting), suite.last_line(file + '.txt')))
        result = readable.read(file + '.json')
        if why := suite.load_failed(result):
            raise suite.Cannot('%s with %s: %s' % (name, text(setting), why))
        (load,) = result['loads']
        if not load['runs'] or not all(run['done_in_time'] for run in load['runs']):
            raise suite.Cannot('%s with %s: a run has no answers' % (name, text(setting)))
        return load

    def tell(self, name, setting, rates, more=''):
        print('%-7s %-64s %s%s' % (name, text(setting), ' '.join('%9.0f' % one for one in rates),
                                   more), flush=True)

    def rates(self, name, setting, which):
        """Requests a second, of one run."""
        (load,) = self.results(name, setting, which, [['--warm-up', str(WARM_UP)]])
        found = rates_of(load)
        self.tell(name, setting, found)
        return found

    def last(self, name, setting, which, half):
        """Requests a second of some runs, and the P99 at the rate `half`."""
        full, calm = self.results(name, setting, which, [
            ['--warm-up', str(WARM_UP), '--runs', str(RUNS)],
            ['--warm-up', str(SHORT_WARM_UP), '--rate', str(half)]])
        found, (late, _) = rates_of(full), compare.within(calm['runs'][0]['latency'], 990)
        self.tell(name, setting, found, '   P99 %s at %d/s' % (compare.time_text(late), half))
        return found, late

    def of(self, name):
        """The server's part of settings.json."""
        rates = {setting: self.rates(name, setting, 'start 1') for setting in self.settings[name]}
        kept = near(rates)
        for setting in reversed(self.settings[name]):
            if setting in kept:
                rates[setting] += self.rates(name, setting, 'start 2')
        finals = by_rate({setting: rates[setting] for setting in kept})[:2]
        half = round(statistics.mean(rates[finals[0]]) / 2)
        if (more := self.tried_last(name)) != NOTHING:
            finals.append((finals[0][0] + more[0], finals[0][1] + more[1]))

        # Compared by these runs alone: they were made in turns, and none was chosen for its luck.
        fast, late = {setting: [] for setting in finals}, {setting: [] for setting in finals}
        for turn in range(self.starts):
            for setting in reversed(finals) if turn % 2 else finals:
                found, its = self.last(name, setting, 'end %d' % (turn + 1), half)
                fast[setting] += found
                late[setting].append(its)
        chosen = by_rate(fast)[0]
        return {'arguments': list(chosen[0]), 'environment': dict(chosen[1]),
                'note': note_of(chosen, late, half)}

    def run(self):
        self.base.look()
        began = time.monotonic()
        os.makedirs(self.base.folder, exist_ok=True)
        division = [self.base.division.server, self.base.division.tool,
                    self.base.division.databases]
        measure = {'programs': {name: suite.digest(self.base.programs[name])
                                for name in self.names},
                   'load tool': suite.digest(self.base.load), 'division': division,
                   'seconds': [WARM_UP, SHORT_WARM_UP, SECONDS], 'short': self.short}
        kept = suite.read_json(self.base.path('sweep.json'))
        if kept not in (None, measure):
            raise suite.Cannot('%s was begun with other programs or another division: take a new '
                               'folder' % self.base.folder)
        suite.keep_json(self.base.path('sweep.json'), measure)
        print(self.base.division.text())
        print('at most about %.0f minutes when nothing is there yet; requests a second:' %
              self.minutes(), flush=True)
        chosen, failed = {}, False
        with (contextlib.nullcontext() if self.short else
              lock.measuring('the settings of the servers', max_load=2.0, wait=suite.PATIENCE)):
            if busy := suite.wait_for_quiet():
                print('NOT QUIET:', busy)
            for name in self.names:
                try:
                    chosen[name] = self.of(name)
                except (suite.Cannot, database.Missing, readable.Unreadable) as why:
                    print('%s has no settings: %s' % (name, why), flush=True)
                    failed = True
        suite.keep_json(self.base.path('settings.json'), {'division': division, 'servers': chosen})
        for name, its in chosen.items():
            print('%-7s is fastest with %s' % (
                name, text((its['arguments'], its['environment'].items()))))
            if its['note']:
                print('       ', its['note'])
        print('%.0f minutes' % ((time.monotonic() - began) / 60))
        if self.busy:
            suite.remove(*(file for files in self.busy for file in files))
            print('THE COMPUTER WAS BUSY in %d of %d starts, so the settings may be wrong ones. '
                  'The same command makes these starts again.' % (len(self.busy), self.done))
        return not failed and not self.busy


def rates_of(load):
    return [run['done_in_time'] / load['asked']['seconds'] for run in load['runs']]


def asked_for(words):
    parser = suite.options_of(__doc__)
    parser.add_argument('--try', action='store_true', dest='short')
    said = parser.parse_args(words)
    if said.settings:
        raise suite.Cannot('--settings is what this program looks for')
    return Sweep(suite.Suite(ways=['http1'], starts=1, **suite.made_of(said)), said.short)


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
