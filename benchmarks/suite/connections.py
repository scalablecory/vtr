#!/usr/bin/env python3
"""Looks for the settings with which each server of the suite is fastest: above all, how many
connections to PostgreSQL it should have. suite.py --settings FOLDER/settings.json measures with
them, on the same division of the processors.

  connections.py FOLDER [--division 1/2/4] [--servers vtr,tokio,aspnet] [--try]

It is done in the same way for each server, by load without a rate over HTTP/1.1 with 64
connections. A shop gets `browse`. For TechEmpower's tests vtr and ASP.NET Core get a number of
their own, by the four calls that ask PostgreSQL, each by itself: a server's rate is the geometric
mean of the four, and so is its P99. Tokio keeps the number of its entry there, one for each
processor. Each start of a server has fresh databases, and begins with load until the server no
longer gets faster (warming.py).

1. Each number of connections in the list below gets one start, from the fewest on. More are not
   tried once two in a row were far behind the best. When the fewest are the best, still fewer are
   tried. For Tokio's shop, which lends some of its connections to who writes, the best two then get
   the other share of lent ones.
2. The one that the rule below takes, the one that it takes of the others, and the first with what
   is only for some servers, get two starts each, in turns. What is only for some is Tokio on one
   thread when it has one processor, and .NET's collector with all its heaps when it has more.

The rule, for every server: the fastest wins, and among those whose rate is within 3 % of it the
one with the lowest P99 at full load. A lower P99 that costs more than that is not taken but told,
here and on the page of suite.py. The 3 % are chosen, not measured: they are what warming.py takes
for no difference. So the page says how much the starts of the same setting differed in step 2, and
when that was more than 3 %.

In step 1 ASP.NET Core's server is told to compile its code again without a delay, which saves a
minute of each start. That makes it 4 % slower in the end, so it serves to choose the two alone. In
step 2, as in suite.py, it has .NET's own setting.

In step 2 each start of a shop also gets a load at half of the server's rate. When another setting
of that step has a clearly lower P99 there, settings.json has a note of it for the page.

page.txt has the requests a second, the P50 and the P99 of each start. The same command goes on in
a folder that was begun. Keep the computer quiet, as for suite.py. --try says whether it works, on a
busy computer too: the fewest and the most connections of each list, one start at the end, and loads
of a second or two. What it finds means nothing. It ends with 0 when each server has its settings,
and with 1 when one has none or other programs had the load tool's processors in a start. The same
command then makes such starts again.
"""
import contextlib
import dataclasses
import os
import statistics
import sys
import time

import suite  # first: it says where lock is
import compare
import database
import lock
import programs
import readable
import suite_rows
import warming

SHORT_WARM_UP, SECONDS = 3, 6
START = 9  # seconds for the start and end of a server and its databases, about
NEAR = 0.85  # of the best one's rate: a setting below that is far behind
AS_FAST = 0.97  # of the best one's rate: a setting from there on is as fast
STARTS = 2  # at the end
CLEARLY = 0.8  # of the P99 that the setting has which was taken

# How many connections, at most 100 (contract.md). Npgsql gives one to one statement at a time, so
# few make the 64 requests wait. 18 are those of ASP.NET Core's entry at TechEmpower.
COUNTS = {'vtr': (4, 8, 16, 32, 64, 100), 'tokio': (4, 8, 16, 32, 64, 100),
          'aspnet': (8, 16, 32, 64, 100)}
FEWER = {'vtr': ((2, 3), (1,)), 'tokio': ((2, 3),), 'aspnet': ((4, 6), (2,))}
OF_TECHEMPOWER, FEWER_OF_TECHEMPOWER = (4, 8, 18, 40, 100), ((2, 3), (1,))
CALLS = ('db', 'queries', 'updates', 'fortunes')  # TechEmpower's that ask PostgreSQL
SHARE, OTHER_SHARE = 4, 2  # one in so many of Tokio's is lent to who writes
# In step 1, so that the order of the settings is known sooner.
AT_FIRST = {'aspnet': (('DOTNET_TC_CallCountingDelayMs', '0'),)}
WARM = {'aspnet': (56, 104)}  # seconds of load until it no longer gets faster: in step 1, and later
NOTHING = ((), ())


@dataclasses.dataclass(frozen=True)
class Look:
    """For the best setting of one program. `name` is what settings.json calls it (programs.py),
    `rows` what it is asked (suite_rows.py), and `warm` the row that it warms up with."""
    name: str
    server: str
    rows: tuple
    warm: str
    counts: tuple
    fewer: tuple


@dataclasses.dataclass(frozen=True)
class Seen:
    """One run: requests a second, and the times in ns. A time that is `..._tools` is an upper limit
    (compare.LIMIT), and nothing is chosen for one."""
    rate: float
    p50: float
    p99: float
    p50_tools: bool = False
    p99_tools: bool = False

    def text(self, which):
        return ('< ' if getattr(self, which + '_tools') else '') + compare.time_text(
            getattr(self, which))


def looks(servers):
    return [*(Look(name, name, ('browse',), 'browse', COUNTS[name], FEWER[name])
              for name in servers),
            *(Look(programs.found_as(name), name, CALLS, 'queries', OF_TECHEMPOWER,
                   FEWER_OF_TECHEMPOWER)
              for name in servers if programs.found_as(name) in programs.LOOKED_FOR)]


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


def together(starts):
    """The runs of some starts of a setting as one: `starts` has {row: Seen} of each. The mean of
    the starts for each row, and the geometric mean of the rows, whose last digits are noise."""
    return Seen(*(round(statistics.geometric_mean(
        statistics.mean(getattr(start[row], what) for start in starts) for row in starts[0]), 3)
        for what in ('rate', 'p50', 'p99')),
        *(any(getattr(its, what) for start in starts for its in start.values())
          for what in ('p50_tools', 'p99_tools')))


def by_rate(tried):
    """{setting: its starts} -> the settings, the fastest first."""
    return sorted(tried, key=lambda setting: -together(tried[setting]).rate)


def taken(tried, best=None):
    """By the rule: of {setting: its starts} the one with the lowest P99 among those that are as
    fast as the fastest, or as `best`. When none is, the fastest. A P99 that is only an upper limit
    is no better and no worse than another: of those and the lowest one the fastest is taken."""
    order = by_rate(tried)
    best = best or together(tried[order[0]]).rate
    near = {one: its for one in order if (its := together(tried[one])).rate >= AS_FAST * best}
    lowest = min((one for one, its in near.items() if not its.p99_tools),
                 key=lambda one: near[one].p99, default=None)
    return next((one for one, its in near.items() if its.p99_tools or one == lowest), order[0])


def differed(name, tried):
    """How far the starts of one setting were apart, at most."""
    most_apart = 0
    for starts in tried.values():
        rates = [together([start]).rate for start in starts]
        most_apart = max(most_apart, max(rates) / min(rates) - 1)
    out = '%s: starts of the same setting differed by up to %.1f %%' % (name, 100 * most_apart)
    if most_apart <= 1 - AS_FAST:
        return out + '.'
    return out + (', more than the %.0f %% within which the P99 decides. Another run may take '
                  'another setting.' % (100 * (1 - AS_FAST)))


def price_of(chosen, tried):
    """What a clearly lower P99 at full load would cost, of the fastest that has one."""
    its = together(tried[chosen])
    calmer = {one: starts for one, starts in tried.items()
              if together(starts).p99 <= CLEARLY * its.p99 and together(starts).rate < its.rate
              and not its.p99_tools and not together(starts).p99_tools}
    if not calmer:
        return ''
    other = by_rate(calmer)[0]
    lower = together(calmer[other])
    return ('At full load its P99 was %s with %s, and %s with %s, which answered %.0f %% fewer '
            'requests a second (one start of each).' % (
                compare.time_text(its.p99), text(chosen), compare.time_text(lower.p99),
                text(other), 100 * (1 - lower.rate / its.rate)))


def note_of(chosen, late, rate):
    """`late` has the P99 of each start in ns, {setting: [ns]}, at `rate`; None for one that is only
    an upper limit."""
    late = {setting: its for setting, its in late.items() if None not in its}
    if chosen not in late:
        return ''
    other = min(late, key=lambda setting: statistics.mean(late[setting]))
    its, best = late[chosen], late[other]
    if max(best) >= min(its) or statistics.mean(best) > CLEARLY * statistics.mean(its):
        return ''
    return ('At %s requests a second, about half of what it can do, its P99 is %s with these '
            'settings and %s with %s.' % (
                compare.rate_text(rate), compare.time_text(statistics.mean(its)),
                compare.time_text(statistics.mean(best)), text(other)))


class Sweep:
    """`base` is a suite.Suite: its folder, division, programs and load tool."""

    def __init__(self, base, short=False):
        self.base, self.looks, self.short = base, looks(base.servers), short
        self.starts, self.settles, self.seconds = (
            (1, 0, 1) if short else (STARTS, SHORT_WARM_UP, SECONDS))
        self.done, self.busy = 0, []  # starts, and the notes of those on a busy computer
        self.page = []

    def say(self, line):
        print(line, flush=True)
        self.page.append(line)

    def take(self, look):
        self.base.take(suite_rows.ROWS[look.warm])
        # For twice the shortest warm-up; a server that needs longer is not one of the fastest.
        self.base.cold = self.base.cold_for(2 * warming.SHORTEST + 2 * self.seconds)

    def tried_last(self, look):
        """Nothing for TechEmpower's programs, which have other names: the entry chose that."""
        return tried_last(look.name, len(self.base.division.server))

    def possible(self, look, counts):
        """vtr's server has a connection for each processor at least. A try has the ends alone."""
        least = len(self.base.division.server) if look.server == 'vtr' else 1
        out = [count for count in counts if count >= least]
        return [*out[:1], *out[1:][-1:]] if self.short else out

    def minutes(self, look):
        """About, when nothing is there yet and the fewest connections are not the best."""
        first, later = (self.base.piece,) * 2 if self.short else map(
            warming.took, WARM.get(look.server, (warming.SHORTEST,) * 2))
        load = self.settles + self.seconds + 1
        count = len(self.possible(look, look.counts))
        count += 2 * (look.name == 'tokio' and not self.short)
        finals = 2 + (self.tried_last(look) != NOTHING)
        half = load if look.name == look.server else 0
        return (count * (START + first + len(look.rows) * load) +
                finals * self.starts * (START + later + len(look.rows) * load + half)) / 60

    @contextlib.contextmanager
    def running(self, look, setting, more=()):
        self.base.given[look.server] = {'arguments': list(setting[0]),
                                        'environment': dict((*setting[1], *more))}
        with self.base.running(look.server) as shop:
            yield shop

    def start(self, look, setting, which, more=(), half=None):
        """One start: {row: Seen} at full load, and the Seen of the first row at the rate `half`.
        What is there is not measured again."""
        base = self.base.path('%s %s, %s' % (look.name, text(setting), which))
        loads = {'%s, %s' % (base, row): (row, ()) for row in look.rows}
        if half:
            loads[base + ', half'] = look.rows[0], ('--rate', str(half))
        if (warm := suite.read_json(base + '.json')) is None:
            suite.remove(*(file + '.json' for file in loads))
            with self.running(look, setting, more) as shop:
                warm = self.warm(look, setting, shop, base)
                for file, (row, options) in loads.items():
                    self.base.row = suite_rows.ROWS[row]
                    with open(file + '.txt', 'w', encoding='utf-8') as said:
                        self.base.ask(look.server, shop, 'http1', said, *options, '--warm-up',
                                      str(self.settles), '--seconds', str(self.seconds),
                                      '--result', file + '.json')
                    self.check(look, setting, file)
            suite.keep_json(base + '.json', warm)  # last: the start is whole
        if not warm['steady']:
            self.say('%s with %s was still getting faster after %d s' % (
                look.name, text(setting), warm['seconds']))
        found = {file: self.check(look, setting, file) for file in loads}
        self.done += 1
        # The tool has its processors for itself, so other programs were on them.
        if any('the tool stood in line' in load['doubts'] for load in found.values()):
            self.busy.append(base + '.json')
        seen = {loads[file][0]: seen_in(load) for file, load in found.items()
                if not file.endswith(', half')}
        self.tell(look, setting, which, seen)
        if not half:
            return seen, None
        late = seen_in(found[base + ', half'])
        self.line(look, setting, which, 'at %d/s' % half, late)
        return seen, late

    def warm(self, look, setting, shop, file):
        """Until it no longer gets faster, by HTTP/1.1."""
        self.base.row = suite_rows.ROWS[look.warm]
        try:
            return self.base.warm(look.server, shop, ['http1'], file)
        except suite.Cannot as why:
            raise suite.Cannot('%s with %s: %s' % (look.name, text(setting), why)) from None

    @staticmethod
    def check(look, setting, file):
        if not os.path.exists(file + '.json'):
            raise suite.Cannot('%s with %s: there was no result: %s' % (
                look.name, text(setting), suite.last_line(file + '.txt')))
        result = readable.read(file + '.json')
        if why := suite.load_failed(result):
            raise suite.Cannot('%s with %s: %s' % (look.name, text(setting), why))
        (load,) = result['loads']
        if not load['runs']:
            raise suite.Cannot('%s with %s: no run ended' % (look.name, text(setting)))
        return load

    def tell(self, look, setting, which, seen):
        for row, its in seen.items():
            self.line(look, setting, which, row, its)
        if len(seen) > 1:
            self.line(look, setting, which, 'all of them', together([seen]))

    def line(self, look, setting, which, what, its):
        self.say(LINE % (look.name, text(setting), which, what, compare.rate_text(its.rate),
                         its.text('p50'), its.text('p99')))

    def first(self, look, setting):
        """Step 1."""
        return self.start(look, setting, 'start 1', AT_FIRST.get(look.server, ()))[0]

    def by_count(self, look):
        """{how many connections: the start}, of those that are worth one."""
        starts, rates = {}, {}

        def tried(count):
            starts[count] = self.first(look, setting_of(look.name, count))
            rates[count] = together([starts[count]]).rate
        for count in self.possible(look, look.counts):
            tried(count)
            if len(rates) > 2 and max(list(rates.values())[-2:]) < NEAR * max(rates.values()):
                break
        for fewer in () if self.short else look.fewer:
            if max(rates, key=rates.get) != min(rates):
                break
            for count in self.possible(look, fewer):
                tried(count)
        return starts

    def of(self, look):
        """The program's part of settings.json."""
        self.take(look)
        counts = self.by_count(look)
        tried = {setting_of(look.name, count): [start] for count, start in counts.items()}
        if look.name == 'tokio' and not self.short:
            for one in by_rate({count: [start] for count, start in counts.items()})[:2]:
                other = setting_of(look.name, one, OTHER_SHARE)
                if other not in tried:  # of 2 and of 3 either share is one
                    tried[other] = [self.first(look, other)]
        ahead = taken(tried)
        rest = {setting: its for setting, its in tried.items() if setting != ahead}
        best = together(tried[by_rate(tried)[0]]).rate
        finals = [ahead, *([taken(rest, best)] if rest else [])]
        half = round(together(tried[ahead]).rate / 2) if look.name == look.server else None
        if (more := self.tried_last(look)) != NOTHING:
            finals.append((ahead[0] + more[0], ahead[1] + more[1]))

        # Compared by these runs alone: they were made in turns, and none was chosen for its luck.
        fast, late = {setting: [] for setting in finals}, {setting: [] for setting in finals}
        for turn in range(self.starts):
            for setting in reversed(finals) if turn % 2 else finals:
                seen, calm = self.start(look, setting, 'end %d' % (turn + 1), half=half)
                fast[setting].append(seen)
                late[setting].append(None if calm is None or calm.p99_tools else calm.p99)
        chosen = taken(fast)
        if self.starts > 1:
            self.say(differed(look.name, fast))
        # In step 1 all had the same conditions, but what is tried last was not there.
        notes = [price_of(chosen if chosen in tried else ahead, tried),
                 note_of(chosen, late, half) if half else '']
        return {'arguments': list(chosen[0]), 'environment': dict(chosen[1]),
                'note': ' '.join(filter(None, notes))}

    def check_folder(self):
        """What all starts of a folder have to have in common. Raises Cannot for a folder that was
        begun with something else, and writes nothing."""
        digests = {}
        for look in self.looks:
            self.take(look)
            digests[look.name] = suite.digest(self.base.programs[look.server])
        its = self.base.division
        measure = {'programs': digests, 'load tool': suite.digest(self.base.load),
                   'division': [its.server, its.tool, its.databases],
                   'warm-up': warming.RULE, 'seconds': [self.settles, self.seconds],
                   'short': self.short}
        if suite.read_json(self.base.path('sweep.json')) not in (None, measure):
            raise suite.Cannot('%s was begun with other programs or another division: take a new '
                               'folder' % self.base.folder)
        return measure

    def run(self):
        for look in self.looks:
            self.take(look)
            self.base.look()
        began, measure = time.monotonic(), self.check_folder()
        os.makedirs(self.base.folder, exist_ok=True)
        suite.keep_json(self.base.path('sweep.json'), measure)
        self.say(self.base.division.text())
        print('about %.0f minutes when nothing is there yet' % sum(map(self.minutes, self.looks)))
        self.say(LINE % ('', '', '', '', 'a second', 'P50', 'P99'))
        chosen, failed = {}, False
        with (contextlib.nullcontext() if self.short else
              lock.measuring('the settings of the servers', max_load=2.0, wait=suite.PATIENCE)):
            if busy := suite.wait_for_quiet(0 if self.short else suite.PATIENCE):
                self.say('NOT QUIET: ' + busy)
            for look in self.looks:
                try:
                    chosen[look.name] = self.of(look)
                except (suite.Cannot, database.Missing, readable.Unreadable) as why:
                    self.say('%s has no settings: %s' % (look.name, why))
                    failed = True
        suite.keep_json(self.base.path('settings.json'), {
            'division': measure['division'], 'servers': chosen})
        self.say('\nTaken: the fastest, and among those within %.0f %% of it the one with the '
                 'lowest P99 at full load.' % (100 * (1 - AS_FAST)))
        if any(' < ' in line for line in self.page):
            self.say(compare.LIMIT)
        for name, its in chosen.items():
            self.say('%s: %s' % (name, text((its['arguments'], its['environment'].items()))))
            if its['note']:
                self.say('  ' + its['note'])
        if self.short:
            self.say('A TRIAL (--try), to see whether it works: these settings mean nothing.')
        elif self.busy:
            suite.remove(*self.busy)
            self.say('THE COMPUTER WAS BUSY in %d of %d starts, so the settings may be wrong ones. '
                     'The same command makes these starts again.' % (len(self.busy), self.done))
        with open(self.base.path('page.txt'), 'w', encoding='utf-8') as page:
            page.write('\n'.join(self.page) + '\n')
        print('This took %.1f minutes. The page is %s.' % (
            (time.monotonic() - began) / 60, self.base.path('page.txt')))
        return not failed and (self.short or not self.busy)


LINE = '%-18s %-44s %-8s %-12s %9s %8s %8s'


def seen_in(load):
    (run,) = load['runs']
    return Seen(run['done_in_time'] / load['asked']['seconds'],
                *(compare.within(run['latency'], share)[0] for share in (500, 990)),
                *(compare.Side([load]).is_the_tools(share) for share in (500, 990)))


def asked_for(words):
    parser = suite.options_of(__doc__)
    parser.add_argument('--try', action='store_true', dest='short')
    said = parser.parse_args(words)
    if said.settings:
        raise suite.Cannot('--settings is what this program looks for')
    kind = suite.Trial if said.short else suite.Suite
    suite.on_windows.beside.at_normal_priority = said.windows and not said.short
    return Sweep(kind(ways=['http1'], starts=1, **suite.made_of(said)), said.short)


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
