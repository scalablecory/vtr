#!/usr/bin/env python3
"""Looks for the settings with which each server of the suite is fastest: above all, how many
connections to PostgreSQL it should have. suite.py --settings FOLDER/settings.json measures with
them, on the same division of the processors.

  connections.py FOLDER [--division 1/2/4] [--servers vtr,tokio,aspnet] [--try]

It is done in the same way for each server, by the usual load without a rate (`browse`, HTTP/1.1,
64 connections). Each start of a server has fresh databases, and begins with that load until the
server no longer gets faster (warming.py).

1. Each number of connections in the list below gets one start, from the fewest on, and the end of
   that load is its result. More are not tried once two in a row were far behind the best. When the
   fewest are the best, still fewer are tried. For Tokio, which lends some of its connections to who
   writes, the best two then get the other share of lent ones.
2. The best two, and the best one with what is only for some servers, get four runs each: two starts
   in turns with two runs. What is only for some is Tokio on one thread when it has one processor,
   and .NET's collector with all its heaps when it has more. The setting with the most requests a
   second in these runs is the server's.

In step 1 ASP.NET Core's server is told to compile its code again without a delay, which saves a
minute of each start. That makes it 4 % slower in the end, so it serves to choose the two alone. In
step 2, as in suite.py, it has .NET's own setting.

After the runs of step 2 each start gets a load at half of the server's rate. When another setting
of that step has a clearly lower P99 there, settings.json has a note of it for the page.

The same command goes on in a folder that was begun. Keep the computer quiet, as for suite.py.
--try says whether it works, on a busy computer too: the fewest and the most connections of the list
for each server, one start at the end, and loads of a second or two. What it finds means nothing.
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
import warming

SHORT_WARM_UP, SECONDS = 3, 6
START = 9  # seconds for the start and end of a server and its databases, about
NEAR = 0.85  # of the best one's rate: a setting below that is far behind
STARTS, RUNS = 2, 2  # at the end
CLEARLY = 0.8  # of the P99 that the fastest setting has

# How many connections, at most 100 (contract.md). Npgsql gives one to one statement at a time, so
# few make the 64 requests wait.
COUNTS = {'vtr': (4, 8, 16, 32, 64, 100), 'tokio': (4, 8, 16, 32, 64, 100),
          'aspnet': (8, 16, 32, 64, 100)}
FEWER = {'vtr': ((2, 3), (1,)), 'tokio': ((2, 3),), 'aspnet': ((4, 6), (2,))}
SHARE, OTHER_SHARE = 4, 2  # one in so many of Tokio's is lent to who writes
# In step 1, so that the order of the settings is known sooner.
AT_FIRST = {'aspnet': (('DOTNET_TC_CallCountingDelayMs', '0'),)}
WARM = {'aspnet': (56, 104)}  # seconds of load until it no longer gets faster: in step 1, and later
NOTHING = ((), ())


def most(connections, lent=None):
    return ('--connections', str(connections), *(('--lent', str(lent)) if lent else ()))


def setting_of(name, count, share=SHARE):
    return most(count, max(1, count // share) if name == 'tokio' else None), ()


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


def note_of(chosen, late, rate):
    """`late` has the P99 of each start in ns, {setting: [ns]}, at `rate`."""
    other = min(late, key=lambda setting: statistics.mean(late[setting]))
    its, best = late[chosen], late[other]
    if max(best) >= min(its) or statistics.mean(best) > CLEARLY * statistics.mean(its):
        return ''
    return ('At %s requests a second, about half of what it can do, its P99 is %s with these '
            'settings and %s with %s, which answers fewer requests a second at full load.' % (
                compare.rate_text(rate), compare.time_text(statistics.mean(its)),
                compare.time_text(statistics.mean(best)), text(other)))


class Sweep:
    """`base` is a suite.Suite: its folder, division, programs and load tool."""

    def __init__(self, base, short=False):
        self.base, self.names, self.short = base, base.servers, short
        self.starts, self.runs, self.settles, self.seconds = (
            (1, 1, 0, 1) if short else (STARTS, RUNS, SHORT_WARM_UP, SECONDS))
        self.done, self.busy = 0, []  # starts, and the files of those on a busy computer
        # For twice the shortest warm-up; a server that needs longer is not one of the fastest.
        base.cold = base.cold_for(2 * warming.SHORTEST + self.runs * self.seconds)

    def tried_last(self, name):
        return tried_last(name, len(self.base.division.server))

    def possible(self, name, counts):
        """vtr's server has a connection for each processor at least. A try has the ends alone."""
        least = len(self.base.division.server) if name == 'vtr' else 1
        out = [count for count in counts if count >= least]
        return [*out[:1], *out[1:][-1:]] if self.short else out

    def minutes(self):
        """About, when nothing is there yet and the fewest connections are not the best."""
        seconds = 0
        for name in self.names:
            first, later = (self.base.piece,) * 2 if self.short else map(
                warming.took, WARM.get(name, (warming.SHORTEST,) * 2))
            count = len(self.possible(name, COUNTS[name]))
            count += 2 * (name == 'tokio' and not self.short)
            finals = 2 + (self.tried_last(name) != NOTHING)
            last = (START + later + self.runs * (self.seconds + 1) + self.settles + self.seconds
                    + 3)
            seconds += count * (START + first) + finals * self.starts * last
        return seconds / 60

    @contextlib.contextmanager
    def running(self, name, setting, more=()):
        self.base.given[name] = {'arguments': list(setting[0]),
                                 'environment': dict((*setting[1], *more))}
        with self.base.running(name) as shop:
            yield shop

    def warm(self, name, setting, shop, file):
        """Until it no longer gets faster, by HTTP/1.1."""
        try:
            return self.base.warm(name, shop, ['http1'], file)
        except suite.Cannot as why:
            raise suite.Cannot('%s with %s: %s' % (name, text(setting), why)) from None

    def results(self, name, setting, which, loads):
        """One start with some loads, each a list of the load tool's options. Their results; what
        is there is not measured again."""
        start = self.base.path('%s %s, %s' % (name, text(setting), which))
        files = ['%s, load %d' % (start, n + 1) for n in range(len(loads))]
        if not all(os.path.exists(file + '.json') for file in files):
            suite.remove(*(file + '.json' for file in files))
            with self.running(name, setting) as shop:
                self.slow_to_warm(name, setting, self.warm(name, setting, shop, start))
                for file, options in zip(files, loads, strict=True):
                    with open(file + '.txt', 'w', encoding='utf-8') as said:
                        self.base.ask(name, shop, 'http1', said, *options, '--seconds',
                                      str(self.seconds), '--result', file + '.json')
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

    @staticmethod
    def slow_to_warm(name, setting, its):
        if not its['steady']:
            print('%s with %s was still getting faster after %d s' % (
                name, text(setting), its['seconds']), flush=True)

    def first(self, name, setting):
        """Step 1: requests a second at the end of the warm-up of one start, which is kept."""
        file = self.base.path('%s %s, start 1' % (name, text(setting)))
        its = suite.read_json(file + '.json')
        if its is None:
            with self.running(name, setting, AT_FIRST.get(name, ())) as shop:
                its = self.warm(name, setting, shop, file)
            suite.keep_json(file + '.json', its)
        self.slow_to_warm(name, setting, its)
        self.done += 1
        if its['disturbed']:
            self.busy.append([file + '.json'])
        self.tell(name, setting, [its['rate']], '   after %d s' % its['seconds'])
        return its['rate']

    def last(self, name, setting, which, half):
        """Requests a second of some runs, and the P99 at the rate `half`."""
        full, calm = self.results(name, setting, which, [
            ['--warm-up', str(self.settles), '--runs', str(self.runs)],
            ['--warm-up', str(self.settles), '--rate', str(half)]])
        found, (late, _) = rates_of(full), compare.within(calm['runs'][0]['latency'], 990)
        self.tell(name, setting, found, '   P99 %s at %d/s' % (compare.time_text(late), half))
        return found, late

    def by_count(self, name):
        """{how many connections: requests a second}, of those that are worth a start."""
        rates = {}
        for count in self.possible(name, COUNTS[name]):
            rates[count] = self.first(name, setting_of(name, count))
            if len(rates) > 2 and max(list(rates.values())[-2:]) < NEAR * max(rates.values()):
                break
        for fewer in () if self.short else FEWER[name]:
            if max(rates, key=rates.get) != min(rates):
                break
            for count in self.possible(name, fewer):
                rates[count] = self.first(name, setting_of(name, count))
        return rates

    def of(self, name):
        """The server's part of settings.json."""
        counts = self.by_count(name)
        rates = {setting_of(name, count): [rate] for count, rate in counts.items()}
        if name == 'tokio' and not self.short:
            for count in sorted(counts, key=counts.get)[:-3:-1]:
                other = setting_of(name, count, OTHER_SHARE)
                if other not in rates:  # of 2 and of 3 either share is one
                    rates[other] = [self.first(name, other)]
        finals = by_rate(rates)[:2]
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
                   'warm-up': warming.RULE, 'seconds': [self.settles, self.seconds],
                   'short': self.short}
        kept = suite.read_json(self.base.path('sweep.json'))
        if kept not in (None, measure):
            raise suite.Cannot('%s was begun with other programs or another division: take a new '
                               'folder' % self.base.folder)
        suite.keep_json(self.base.path('sweep.json'), measure)
        print(self.base.division.text())
        print('about %.0f minutes when nothing is there yet; requests a second:' %
              self.minutes(), flush=True)
        chosen, failed = {}, False
        with (contextlib.nullcontext() if self.short else
              lock.measuring('the settings of the servers', max_load=2.0, wait=suite.PATIENCE)):
            if busy := suite.wait_for_quiet(0 if self.short else suite.PATIENCE):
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
        print('This took %.1f minutes.' % ((time.monotonic() - began) / 60))
        if self.short:
            print('A TRIAL (--try), to see whether it works: these settings mean nothing.')
        elif self.busy:
            suite.remove(*(file for files in self.busy for file in files))
            print('THE COMPUTER WAS BUSY in %d of %d starts, so the settings may be wrong ones. '
                  'The same command makes these starts again.' % (len(self.busy), self.done))
        return not failed and (self.short or not self.busy)


def rates_of(load):
    return [run['done_in_time'] / load['asked']['seconds'] for run in load['runs']]


def asked_for(words):
    parser = suite.options_of(__doc__)
    parser.add_argument('--try', action='store_true', dest='short')
    said = parser.parse_args(words)
    if said.settings:
        raise suite.Cannot('--settings is what this program looks for')
    kind = suite.Trial if said.short else suite.Suite
    return Sweep(kind(ways=['http1'], starts=1, **suite.made_of(said)), said.short)


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
