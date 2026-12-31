#!/usr/bin/env python3
"""Two servers beside each other, by results of the load tool (load --result FILE).

  compare.py A1 A2 A3 A4 A5 vs B1 B2 B3 B4 B5   # each file of another start of its server
  compare.py --planned 10 A*.json vs B*.json    # and says when there are not as many of each
  compare.py A B                                # the numbers of two files, without a verdict

One start of a server is one measurement, however many runs it had: what differs from start to
start is in all of them. So a difference is named only from several starts of each server, each with
a fresh database, that were measured in turns (A B, B A, A B, ...). The files know their times and
their servers, and this program looks. How many starts it will be is chosen before the first one:
who adds starts until something shows finds a difference between equal servers on 7 of 100 pages.

A start's value is the median of its runs, also of their percentiles, and a side's is the mean of
its starts (the geometric one). What the computer became slower or faster by from the first start to
the last, as a straight line, is taken out of the differences. One is named when dealing the starts
out to the two sides in all other ways makes the largest difference on the page as clear in 1 of 100
ways at most. So the page is wrong about two equal servers in 1 of 100 comparisons, however many
lines it has. The main line (MAIN, named in contract.md and techempower.md) is judged apart from the
others, also with 1 in 100: it needs fewer starts.

It ends with 0 when it had a verdict for each load, whatever it is, with 1 when it had none for one,
and with 2 when it could not read the files.
"""
import datetime
import itertools
import json
import math
import operator
import random
import re
import statistics
import sys

import readable

SETTINGS = [('scenario', 'scenario'), ('count', 'rows'), ('protocol', 'protocol'), ('tls', 'TLS'),
            ('connections', 'connections'), ('addresses', 'addresses'),
            ('at_once', 'requests at once'), ('rate', 'rate'),
            ('server_cpu', "share of the server's CPU"), ('seconds', 'seconds of a run'),
            ('warm_up_seconds', 'seconds of warm-up'), ('headers', 'headers')]
MAIN = ('browse', 'db')  # the scenarios whose requests a second, without a rate, are the main line
RARE = 0.01  # how often a page may name a difference between two equal servers
MOST_WAYS = 20_000  # of dealing the starts out that are tried; of more, so many are drawn
STEP = 1 / 128  # of a time, the most that a histogram rounds it up (load/histogram.hpp)
SEEN_MOSTLY = 0.84  # standard errors beyond the limit, where 4 of 5 comparisons show a difference
UNEVEN = 2  # times as wide as the other's: from here on the odds of a wrong difference are worse
LEAST = {500: 20, 900: 100, 990: 1000}  # requests of a run: ten are beyond the percentile
SAME = 'no difference shown'
STOOD = 'the tool stood still'  # what the load tool then doubts (load/report.cpp)
LIMIT = ('"<" before a time: the server was faster than that, and nobody can say by how much, '
         "since the load tool's own delay is over half of it. No two servers are told apart by "
         'such a time.')

Unreadable = readable.Unreadable


def joined(all_times):
    """Several histograms as one."""
    counts, most, unfinished = {}, 0, []
    for each in all_times:
        for up_to, count in zip(each['up_to_ns'], each['counts'], strict=True):
            counts[up_to] = counts.get(up_to, 0) + count
        most = max(most, each['most_ns'])
        if each.get('unfinished_from_ns') is not None:
            unfinished.append(each['unfinished_from_ns'])
    steps = sorted(counts)
    return {'up_to_ns': steps, 'counts': [counts[step] for step in steps], 'most_ns': most,
            'unfinished_from_ns': min(unfinished, default=None)}


def within(times, per_mille):
    """The time within which so many of 1,000 were finished, and whether it may be longer: as
    histogram::within in load/histogram.hpp. None without a time."""
    total = sum(times['counts'])
    if total == 0:
        return None
    place, seen = max(1, -(-total * per_mille // 1000)), 0
    for up_to, count in zip(times['up_to_ns'], times['counts'], strict=True):
        seen += count
        if seen >= place:
            break
    unfinished = times.get('unfinished_from_ns')
    return min(up_to, times['most_ns']), unfinished is not None and up_to >= unfinished


def time_text(ns):
    for unit, name in ((1e9, 's'), (1e6, 'ms'), (1e3, 'us')):
        if ns >= unit * 0.9995:
            break
    value = ns / unit
    return '%.*f %s' % (2 if value < 9.995 else 1 if value < 99.95 else 0, value, name)


def rate_text(value):
    return '{:,.0f}'.format(value)


def share_text(value):
    return '%.1f %%' % (value * 100)


def size_text(value):
    """As the load tool writes it: of a million bytes each."""
    for unit, name in ((1e9, 'GB'), (1e6, 'MB'), (1e3, 'KB')):
        if value >= unit * 0.9995:
            break
    value /= unit
    return '%.*f %s' % (2 if value < 9.995 else 1 if value < 99.95 else 0, value, name)


def percent_text(part):
    return '%.*f %%' % (1 if abs(part) < 0.0995 else 0, abs(part) * 100)


def mean(values):
    return math.exp(statistics.fmean(map(math.log, values)))


def way_of(asked):
    """HTTP/1.1, HTTPS, h2c, HTTP/2 or HTTP/3."""
    return {('HTTP/1.1', True): 'HTTPS', ('HTTP/2', False): 'h2c'}.get(
        (asked['protocol'], asked['tls']), asked['protocol'])


def nothing_answered(load):
    """Why a load has no rate: in one of its runs nothing was answered before the end. Empty: it
    has one. The load tool tells such a run as it was, with 0 requests a second. That is no number
    of a server, and stands in no mean: whoever takes a load for one asks this first."""
    for run in load['runs']:
        if not run['done_in_time']:
            asked, rest = load['asked'], run.get('rest_seconds')
            return 'it answered nothing by %s in %d s%s' % (
                way_of(asked), asked['seconds'], '' if not run['right'] or not rest else
                '; its last answers came %.1f s after the end' % rest)
    return ''


def not_all_open(load):
    """Why a load was another one than its row says: the server had not taken all connections when
    it began, though the load tool asked again. Empty: all were open, or an older file does not
    say."""
    for run in load['runs']:
        if run.get('not_open'):
            asked = load['asked']
            return 'before the load it took {:,} of {:,} connections by {}'.format(
                asked['connections'] - run['not_open'], asked['connections'], way_of(asked))
    return ''


class Side:
    """One load at the starts of one server: load_runs of load/result.hpp, one of each file."""

    def __init__(self, loads):
        self.loads = loads
        self.asked = loads[0]['asked']

    def rates(self):
        """None when nothing was answered in time in one of the starts."""
        return [] if any(map(nothing_answered, self.loads)) else [
            statistics.median(run['done_in_time'] / load['asked']['seconds']
                              for run in load['runs']) for load in self.loads]

    def seen(self, what):
        """Of each start the median of a part of its runs; none when a run does not have it."""
        its = [[run.get(what) for run in load['runs']] for load in self.loads]
        return [] if any(None in each for each in its) else list(map(statistics.median, its))

    def full_before_the_server(self):
        """That the databases or the load tool could do no more in most of the starts, while the
        server could, with the server's part that was idle; empty: neither."""
        names = {'databases': 'the databases were full', 'tool': 'the load tool was full'}
        its = [load for load in self.loads if load['full'] in names]
        if 2 * len(its) <= len(self.loads):
            return ''
        who = [load['full'] for load in its]
        told = names[who[0]] if len(set(who)) == 1 else ' and '.join(
            '%s in %d of %d starts' % (names[each], who.count(each), len(self.loads))
            for each in names)
        return '%s, and the server had %.0f %% idle' % (
            told, 100 * max(0, 1 - statistics.fmean(Side(its).seen('server_share'))))

    def times(self, per_mille, call=None):
        """Of each start the median of its runs, whether one of the starts' may be longer, and why
        there are none."""
        found, longer = [], False
        for load in self.loads:
            read = []
            for run in load['runs']:
                its = run if call is None else next(
                    (each for each in run['calls'] if each['name'] == call), None)
                if its is None:
                    return [], False, 'not known of both'
                if sum(its['latency']['counts']) < LEAST[per_mille]:
                    return [], False, 'too few requests in a run: it takes %s' % rate_text(
                        LEAST[per_mille])
                read.append(within(its['latency'], per_mille))
            found.append(statistics.median(time for time, _ in read))
            # An unfinished one that is above the median all the same does not move it.
            upper = statistics.median_high(time for time, _ in read)
            longer = longer or any(unfinished and time <= upper for time, unfinished in read)
        return found, longer, ''

    def is_the_tools(self, per_mille, call=None):
        """Whether times() has no more than an upper limit in one of the starts: over half of it is
        the load tool's own delay, or that stood still for long enough to be the P99. The rule is
        of_the_server() of load/tally.hpp."""
        for load in self.loads:
            if per_mille == 990 and STOOD in load['doubts']:
                return True
            read = []
            for run in load['runs']:
                its = run if call is None else next(
                    (each for each in run['calls'] if each['name'] == call), None)
                told = its and within(its['latency'], per_mille)
                own = run.get('tool_late') and within(run['tool_late'], per_mille)
                if told:
                    read.append((told[0], bool(own) and not told[1] and 2 * own[0] > told[0]))
            # One that is below the median all the same does not move it.
            if read and any(limit and time >= statistics.median_low(each for each, _ in read)
                            for time, limit in read):
                return True
        return False

    def time_text(self, per_mille):
        """The mean of times(), with "> " or "< " before it when the true one may be longer or
        shorter; or why there is none."""
        found, longer, why = self.times(per_mille)
        return why or ('> ' if longer else '< ' if self.is_the_tools(per_mille) else ''
                       ) + time_text(mean(found))


class Line:
    """One row of the page: the values of each start on both sides."""

    def __init__(self, name, first, second, text, words, step=0.0, longer=(False, False), why='',
                 tools=(False, False)):
        self.name, self.first, self.second, self.text = name, first, second, text
        self.more, self.less = words
        self.step, self.longer = step, longer
        self.tools = tools  # as Side.is_the_tools(): then it decides nothing
        self.main = False
        # Of judge(): the second side's part more or less, how often two equal servers do that,
        # which difference would mostly have shown, and whether one side is spread much wider.
        self.change = self.chance = self.limit = None
        self.uneven = False
        self.rare = RARE  # how rare a chance is that names a difference
        self.why = why or ('not known of both'
                           if not first or not second or min(first + second) <= 0 else
                           SAME + " (< : mostly the load tool's own delay)" if any(tools) else '')

    def named(self):
        """Whether it says that the servers differ."""
        if self.why or self.chance > self.rare or abs(math.log1p(self.change)) <= self.step * 1.01:
            return False
        # What may be longer counts as it was read, so it can only be the longer one.
        before, after = self.longer
        return not (after if self.change < 0 else before)

    def verdict(self):
        if self.why:
            return self.why
        change = self.change
        before, after = self.longer
        if not self.named():
            if before or after:
                return SAME + ' (> : some had no answer yet)'
            return SAME if self.limit is None else (
                '%s; one of %s would probably have shown' % (
                    SAME, percent_text(max(self.limit, self.step))))
        return '%s%s %s; two equal servers do this in 1 of %s comparisons' % (
            'at least ' if before or after else '', percent_text(change),
            self.more if change > 0 else self.less, rate_text(1 / self.chance))

    def cells(self):
        for values, longer, tools in zip((self.first, self.second), self.longer, self.tools,
                                         strict=True):
            yield '-' if not values else ('> ' if longer else '< ' if tools else '') + self.text(
                mean(values) if min(values) > 0 else statistics.fmean(values))
            yield '' if len(values) < 2 else '%s to %s' % (self.text(min(values)),
                                                           self.text(max(values)))


def lines_of(before, after):
    rates = Line('requests a second', before.rates(), after.rates(), rate_text, ('more', 'fewer'))
    asked = before.asked
    rates.main = asked['scenario'] in MAIN and not asked['rate'] and not asked.get('server_cpu')
    yield rates
    # What it took: of the server at the end of a run, and of the databases that it asked.
    for name, what, text in (("server's CPU", 'server_share', share_text),
                             ("server's memory", 'server_memory', size_text),
                             ("databases' CPU", 'databases_share', share_text)):
        seen = before.seen(what), after.seen(what)
        if any(seen) or what == 'server_share':  # a load without databases has no work of theirs
            yield Line(name, *seen, text, ('more', 'less'))

    def times(name, per_mille, call=None):
        first, a, why = before.times(per_mille, call)
        second, b, why_not = after.times(per_mille, call)
        return Line(name, first, second, time_text, ('longer', 'shorter'), STEP, (a, b),
                    why or why_not, tuple(side.is_the_tools(per_mille, call)
                                          for side in (before, after)))
    for name, per_mille in (('P50', 500), ('P90', 900), ('P99', 990)):
        yield times(name, per_mille)
    calls = [call['name'] for call in before.loads[0]['runs'][0]['calls']]
    for call in calls if len(calls) > 1 else []:
        for name, per_mille in (('P50', 500), ('P99', 990)):
            yield times('%s %s' % (call, name), per_mille, call)


def ways_to_deal(first, second):
    """Which starts are the first side's, in each way to deal them out; the true one is there."""
    both = range(first + second)
    if math.comb(first + second, first) <= MOST_WAYS:
        return list(itertools.combinations(both, first))
    draw = random.Random(1)
    return [tuple(range(first)), *(draw.sample(both, first) for _ in range(MOST_WAYS - 1))]


class Dealing:
    """The ways to deal the starts out to two sides. `places` has the place of each start in time,
    the first side's before the second's. A straight line through all starts in their order, the
    drift of the computer, is taken out of the values and out of the sides: what is left of a side
    is what the drift cannot explain."""

    def __init__(self, first, places):
        self.first, self.many = first, len(places)
        middle = statistics.fmean(places)
        self.at = [each - middle for each in places]
        self.squares = sum(each * each for each in self.at)
        # Each way as the call that takes the first side's values out of all, and its left_of().
        self.ways = [(its, self.left_of(its)) for its in itertools.starmap(
            operator.itemgetter, ways_to_deal(first, self.many - first))]
        its = operator.itemgetter(*range(first))
        self.truth = its, self.left_of(its)

    def left_of(self, its):
        """Of the sum of squares of being on the first side."""
        return (self.first * (1 - self.first / self.many)
                - sum(its(self.at)) ** 2 / self.squares)

    def without_drift(self, values):
        middle = statistics.fmean(values)
        slope = sum(value * at for value, at in zip(values, self.at, strict=True)) / self.squares
        return [value - middle - slope * at for value, at in zip(values, self.at, strict=True)]


class Clearness:
    """How clear one line's difference is, for each way to deal: how many standard errors the first
    side is above or below the second, in logarithms."""

    def __init__(self, line, dealing):
        self.line, self.dealing = line, dealing
        self.logs = dealing.without_drift([math.log(each) for each in line.first + line.second])
        self.squares = sum(each * each for each in self.logs)
        # Values that are read in steps can be equal by that alone.
        self.rounding = max(line.step, 0.002) ** 2 / 12
        self.above, self.spread, self.error = next(self.parts([dealing.truth]))
        self.own = abs(self.above) / self.error

    def parts(self, ways):
        """For each way the first side's more, the square of what one start differs by, and the
        error. A page has a hundred thousand of them, so what they share is looked up once."""
        logs, squares, rounding = self.logs, self.squares, self.rounding
        free = self.dealing.many - 3
        for its, left in ways:
            above = sum(its(logs)) / left
            spread = max(0.0, squares - above * above * left) / free
            yield above, spread, math.sqrt((spread + rounding) / left)

    def of_each_way(self):
        return [abs(above) / error for above, _, error in self.parts(self.dealing.ways)]

    def uneven(self):
        """Whether the starts of one side differ much more than the other's."""
        first = self.dealing.first
        side = self.dealing.without_drift([float(i < first) for i in range(self.dealing.many)])
        rest = [log - self.above * its for log, its in zip(self.logs, side, strict=True)]
        one, other = (sum(each * each for each in its) / (len(its) - 1) + self.rounding
                      for its in (rest[:first], rest[first:]))
        return max(one, other) > UNEVEN ** 2 * min(one, other)


def judge(lines, places, rare=RARE):
    """Gives each line its change, its chance and its limit. A line's chance is in how many ways to
    deal the starts out one line or another would be as clear as it is; those that are clearer than
    it are out of that, since they have been told apart already (Westfall and Young's step-down).
    `places`: as Dealing has them."""
    lines = [each for each in lines if not each.why]
    if not lines:
        return
    dealing = Dealing(len(lines[0].first), places)
    told = sorted((Clearness(line, dealing) for line in lines), key=lambda each: each.own)
    clearest, chances = [0.0] * len(dealing.ways), []
    for each in told:  # from the least clear one up
        clearest = list(map(max, clearest, each.of_each_way()))
        # The two sides exchanged are as clear, but for the last digits.
        chances.append(sum(most >= each.own * (1 - 1e-9) for most in clearest) / len(clearest))
    chance = 0.0
    for each, its in zip(reversed(told), reversed(chances), strict=True):
        each.line.chance = chance = max(chance, its)
    # What the whole page asks of a difference, and more, since this page and the next one that has
    # it know their spread only from a few starts. compare_odds_test.py tries it.
    asked = sorted(clearest)[-1 - int(rare * len(clearest))]
    few = asked * asked / (dealing.many - 3)
    asked += SEEN_MOSTLY * math.sqrt(1 + 1.5 * few + 0.75 * few * few)
    for each in told:
        each.line.rare = rare
        each.line.change = math.expm1(-each.above)
        each.line.uneven = each.uneven()
        if each.spread > each.rounding:  # else nobody knows how much its starts differ
            each.line.limit = math.expm1(each.error * asked)


def setting_text(value):
    if isinstance(value, bool):
        return 'yes' if value else 'no'
    if isinstance(value, list):
        value = ', '.join(value)
    if isinstance(value, float):
        return '%g' % value
    return 'none' if value in (None, '') else str(value)


def page_asked(asked):
    """The part of the address that is the server's to answer."""
    return '' if asked['scenario'] else re.sub(r'^https?://[^/]*', '', asked['address'])


def other_load(before, after):
    """What was asked for that is not the same on both sides."""
    found = []
    for key, name in SETTINGS:
        first, second = before.asked.get(key), after.asked.get(key)
        if key == 'rate' and before.asked.get('server_cpu') and after.asked.get('server_cpu'):
            continue  # it was found, for each
        if first != second:
            found.append('%s: %s, and %s' % (name, setting_text(first), setting_text(second)))
    first, second = page_asked(before.asked), page_asked(after.asked)
    if first != second:
        found.append('page: %s, and %s' % (first or 'the scenario', second or 'the scenario'))
    first, second = (sorted({len(load['runs']) for load in side.loads}) for side in (before, after))
    if 0 not in first + second and (first != second or len(first) > 1):  # not_whole() has the 0
        found.append('runs of a start: %s, and %s' % (first, second))
    return found


def made_from(program):
    origin = program['made_from']
    if not origin.get('commit'):
        return 'from sources that nobody noted'
    return '%s%s, %s' % (origin['commit'][:12], ' with changes' if origin.get('changed') else '',
                         '; '.join(origin.get('compilers') or []) or 'compiler not known')


def about(side, files):
    """The lines that say what a side was. Those of a start that are the same as the last one's are
    left out."""
    told = None
    for each in files:
        machine, server, tool, shop = each['on'], each['server'], each['tool'], each.get('shop')
        yield '%s: %s, %s, load before it %.1f' % (side, each['file'], each['began'],
                                                   machine['load_before'])
        lines = ['  %s, %d processors, %s' % (machine['processor'] or 'processor not known',
                                              machine['processors'], machine['system'])]
        if server['name']:
            lines += ['  server: %s on %d processors (%s) with %d threads, %s' % (
                name_of(server), server['processors'], server['runs_on'], server['threads'],
                made_from(server)), '  started as: ' + ' '.join(server['arguments'])]
        else:
            lines += ['  server: not seen']
        lines += ['  tool: %d threads on %d processors (%s), %s' % (
            tool['threads'], tool['processors'], tool['runs_on'], made_from(tool))]
        if shop:
            lines += ['  databases: %d MB, of version %s of the contract, PostgreSQL %s and '
                      'memcached %s on processors %s' % (
                          round(shop['bytes'] / 1e6), shop['contract'], shop['postgres'],
                          shop['memcached'], shop['runs_on'] or 'that were not seen')]
        last, told = told, re.sub(r':\d{4,}', '', '\n'.join(lines))  # each start has other ports
        if told != last:
            yield from lines


def name_of(server):
    """Without its process number."""
    return re.sub(r' \(process \d+\)$', '', server['name'])


def differing(kinds, files):
    return [name for name, of in kinds if len({repr(of(each)) for each in files}) > 1]


def other_measure(before, after):
    """What differs in how it was measured, so that it is another load as well."""
    return differing([
        ('processor', lambda f: f['on']['processor']),
        ('processors of the computer', lambda f: f['on']['processors']),
        ('processors of the server', lambda f: f['server']['processors']),
        ('processors of the tool', lambda f: f['tool']['processors']),
        ('threads of the tool', lambda f: f['tool']['threads']),
        ('version of the contract', lambda f: (f.get('shop') or {}).get('contract')),
        ('data of the shop', lambda f: (f.get('shop') or {}).get('data')),
        ('cold sessions of the shop', lambda f: (f.get('shop') or {}).get('cold')),
    ], before + after)


def not_alike(before, after):
    """What else differs, or is not as it is to be: then the server is not all that does."""
    every = before + after
    found = differing([
        ('system', lambda f: f['on']['system']),
        ('sources of the tool', lambda f: f['tool']['made_from'].get('commit')),
        ('compiler of the tool', lambda f: f['tool']['made_from'].get('compilers')),
        ('which processors the server has', lambda f: f['server']['runs_on']),
        ('which processors the tool has', lambda f: f['tool']['runs_on']),
        ('which processors the databases have', lambda f: (f.get('shop') or {}).get('runs_on')),
        ('version of PostgreSQL', lambda f: (f.get('shop') or {}).get('postgres')),
        ('version of memcached', lambda f: (f.get('shop') or {}).get('memcached')),
    ], every)
    # Of two programs these differ by themselves.
    alike = [every] if len({name_of(f['server']) for f in every}) == 1 else [before, after]
    found += dict.fromkeys(name for files in alike for name in differing([
        ("compiler of the server or its flags", lambda f: f['server']['made_from'].get(
            'compilers')),
        ('arguments of the server', lambda f: [re.sub(r':\d+', '', word)  # ports of each start
                                               for word in f['server']['arguments']]),
    ], files))
    found += dict.fromkeys(name for files in (before, after) for name in differing([
        ('sources of the server within one side', lambda f: f['server']['made_from'].get(
            'commit'))], files))
    if any(f[program]['made_from'].get('changed') for f in every for program in ('server', 'tool')):
        found.append('files that were changed since the commit, which nobody can look up')
    shops = [f['shop'] for f in every if f.get('shop')]
    if any(shop['new_orders'] or shop['cold_used'] for shop in shops):
        found.append('databases that had been used before')
    elif shops and max(s['bytes'] for s in shops) > 1.02 * min(s['bytes'] for s in shops):
        found.append('size of the database')
    if any(load['asked']['address'].endswith('?...') for f in every for load in f['loads']):
        found.append('query of the address, which the files do not have')
    if not all(f['server']['start'] for f in every):
        found.append('starts of the server, which nobody saw')
    if back := clock_went_back(every):
        found.append(back)
    return found


def load_before(before, after):
    """The two sides' load of the computer, when it is not alike. Each start's has in it what the
    start before it did, so only the means of servers that took turns say anything."""
    first, second = (statistics.fmean(f['on']['load_before'] for f in files)
                     for files in (before, after))
    if abs(first - second) <= max(1, before[0]['on']['processors'] / 20):
        return []
    return ['load of the computer before the runs (%.1f and %.1f on average)' % (first, second)]


def clock_went_back(files):
    """Two files whose times are the other way round than the starts of their servers, which are
    counted from the start of the computer. Empty: there are none."""
    def since(each):
        found = re.search(r', ([0-9.]+) s after', each['server']['start'])
        return float(found[1]) if found else None
    known = [each for each in sorted(files, key=lambda each: each['at'])
             if since(each) is not None]
    for one, other in zip(known, known[1:], strict=False):
        if since(other) < since(one):
            return ('the clock, which went back, or the computer, which was started again: %s is '
                    'later than %s, and its server was started before' % (other['file'],
                                                                         one['file']))
    return ''


def enough(rare):
    """How many starts of each it takes at least for a chance that is so rare: with fewer, dealing
    them out has too few ways."""
    count = 1
    while 2 > rare * math.comb(2 * count, count):
        count += 1
    return count


def not_in_turns(before, after, rare):
    """Why these starts can have no verdict; empty: they can."""
    failed = 'When a start failed, leave out its partner too, or repeat it at once'
    if len(before) == len(after) == 1:
        return 'one start each, and two starts of one server can differ as much as two servers. ' \
               'It takes %d of each, in turns' % enough(rare)
    if min(len(before), len(after)) < enough(rare):
        return '%d and %d starts: take %d of each, in turns' % (
            len(before), len(after), enough(rare))
    if len(before) != len(after):
        return '%d and %d starts: take as many of each. %s' % (len(before), len(after), failed)
    seen = {}
    for each in before + after:
        for what, its in (('start of a server', each['server']['start']),
                          ('copy of the database', (each.get('shop') or {}).get('began'))):
            if its and (what, its) in seen:
                return '%s and %s are of one %s' % (seen[what, its], each['file'], what)
            seen[what, its] = each['file']
    order = sorted([(each['at'], 1, each) for each in before]
                   + [(each['at'], -1, each) for each in after], key=lambda one: one[0])
    back = clock_went_back(before + after)
    back = back and '. Look at ' + back
    ahead, last = 0, None
    for at, side, each in order:
        if last is not None and at < last['at'] + datetime.timedelta(seconds=sum(
                load['asked']['seconds'] * len(load['runs']) for load in last['loads'])):
            return '%s began while %s was measured%s' % (each['file'], last['file'], back)
        ahead, last = ahead + side, each
        if abs(ahead) > 1:
            return ('the servers did not take turns: at %s it was the %s side\'s again. Of each '
                    'two starts one is to be of each server. %s%s' % (
                        each['began'], 'first' if side > 0 else 'second', failed, back))
    return ''


SIDES = ('before', 'after')


def not_whole(before, after, names=SIDES):
    """Why these runs are no measurement of the servers; empty: they are. `names` are the sides'."""
    sides = list(zip(names, (before, after), strict=True))
    for name, side in sides:
        for load in side.loads:
            if not load['runs']:
                return 'nothing was measured %s: %s' % (name, load['missing'] or 'no run ended')
    for name, side in sides:
        wrong = sum(run['went_wrong'] for load in side.loads for run in load['runs'])
        if wrong:
            return '%s requests went wrong %s, of %s' % (rate_text(wrong), name, rate_text(sum(
                run['asked'] for load in side.loads for run in load['runs'])))
        if any(load['failed'] for load in side.loads):
            return 'the runs %s failed: %s' % (name, ', '.join(doubts_of(side)))
        if why := next(filter(None, map(nothing_answered, side.loads)), ''):
            return 'a start %s has no rate: %s' % (name, why)
    full = ['%s %s' % (name, its) for name, side in sides
            if (its := side.full_before_the_server())]
    return 'these numbers are not the servers\' own: %s' % '; '.join(full) if full else ''


def doubts_of(side):
    return list(dict.fromkeys(doubt for load in side.loads for doubt in load['doubts']))


def title_of(asked):
    out = asked['scenario'] or asked['address']
    if asked['rate'] and not asked.get('server_cpu'):
        out += ', %s requests a second' % rate_text(asked['rate'])
    if asked.get('server_cpu'):
        out += ", %d %% of the server's CPU" % asked['server_cpu']
    return '%s, %s%s, %d connections, %d at once' % (
        out, asked['protocol'], ' by TLS' if asked['tls'] else '', asked['connections'],
        asked['at_once'])


class Load:
    """One load of the page, with its lines or why it has none."""

    def __init__(self, before, after, no_verdict, names=SIDES):
        self.before, self.after = before, after
        different = other_load(before, after)
        self.no_verdict = ('these are not the same load. ' + '. '.join(different) if different
                           else not_whole(before, after, names) or no_verdict)
        self.lines = [] if not all(load['runs'] for load in before.loads + after.loads) \
            else list(lines_of(before, after))

    def named(self):
        """The lines that say that the servers differ."""
        return [] if self.no_verdict else [line for line in self.lines if line.named()]

    def text(self, beside):
        """`beside` is what else differs."""
        yield '%s: %d and %d starts of %d runs' % (
            title_of(self.before.asked), len(self.before.loads), len(self.after.loads),
            len(self.before.loads[0]['runs']))
        form = '%-28s%12s  %-22s%12s  %-22s%s'
        if self.lines:
            yield (form % ('', 'before', 'starts', 'after', 'starts', '')).rstrip()
        beside = beside + ['what the tool doubts %s (%s)' % (name, ', '.join(doubts_of(side)))
                           for name, side in (('before', self.before), ('after', self.after))
                           if doubts_of(side)]
        named = self.named()
        for line in self.lines:
            said = line.why if self.no_verdict else line.verdict()
            yield (form % (line.name[:28], *line.cells(),
                           said + (' *' if beside and line in named else ''))).rstrip()
        if self.no_verdict:
            yield 'NO VERDICT: %s.' % self.no_verdict
        if uneven := [line.name for line in named if line.uneven]:
            yield ('The starts of one server differ more than twice as much as the other\'s in: '
                   '%s. There two equal servers do this more often, on 3 to 7 of 100 pages when '
                   'it is three times as much.' % ', '.join(uneven))
        if beside:
            yield '%sThese are not alike either, and may be why: %s.' % ('* ' if named else '',
                                                                        '; '.join(beside))


def loads_of(files):
    """The loads of a side in their order, each of all its starts."""
    if len({len(each['loads']) for each in files}) != 1:
        raise Unreadable('the files of one side do not have the same loads')
    out = []
    for loads in zip(*(each['loads'] for each in files), strict=True):
        side = Side(loads)
        for other in loads[1:]:
            different = other_load(Side(loads[:1]), Side([other]))
            if different and loads[0]['runs'] and other['runs']:
                raise Unreadable('the files of one side do not have the same load. '
                                 + '. '.join(different))
        out.append(side)
    return out


def sides(words):
    names = [[], []]
    if 'vs' in words:
        at = words.index('vs')
        names = [words[:at], words[at + 1:]]
    elif len(words) == 2:
        names = [words[:1], words[1:]]
    if not names[0] or not names[1] or 'vs' in names[1]:
        raise Unreadable('which two? As in: compare.py before*.json vs after*.json')
    if len(set(names[0] + names[1])) != len(names[0] + names[1]):
        raise Unreadable('one file is named twice, and its start counts once')
    return [[readable.read(name) for name in side] for side in names]


def compared(first, second, rare=RARE, keep=None, names=SIDES):
    """The loads of two sides, each a list of files that were read. A page of several comparisons
    asks for a chance that is as many times as `rare`, and shows the lines that keep(asked, line)
    takes: chosen before the numbers are there, since the others are not judged. `names` say in a
    sentence with which side something was."""
    before, after = loads_of(first), loads_of(second)
    if len(before) != len(after):
        raise Unreadable('%d loads before, and %d after' % (len(before), len(after)))
    different = other_measure(first, second)
    no_verdict = ('it was not measured alike: ' + ', '.join(different) if different
                  else not_in_turns(first, second, rare))
    loads = [Load(one, other, no_verdict, names)
             for one, other in zip(before, after, strict=True)]
    for load in loads if keep else ():
        load.lines = [line for line in load.lines if keep(load.before.asked, line)]
    in_order = sorted(each['at'] for each in first + second)
    places = [in_order.index(each['at']) for each in first + second]
    lines = [line for load in loads if not load.no_verdict for line in load.lines]
    for main in (True, False):
        judge([line for line in lines if line.main == main], places, rare)
    return loads


def as_planned(planned, first, second):
    """What to say of the number of starts."""
    if planned is None:
        return ('That holds for a number of starts that was chosen before the first one '
                '(--planned N).')
    if planned == len(first) == len(second):
        return 'As many starts were planned.'
    return ('BUT %d starts of each were planned, and these are %d and %d: who looks and goes on, '
            'or stops when something shows, names a difference on 7 of 100 pages.' % (
                planned, len(first), len(second)))


def page(words):
    """Its lines, and whether each load has a verdict."""
    planned = None
    if words and words[0] == '--planned':
        if len(words) < 2 or not words[1].isdecimal():
            raise Unreadable('--planned takes the number of starts of each server')
        planned, words = int(words[1]), words[2:]
    first, second = sides(words)
    loads = compared(first, second)
    beside = not_alike(first, second)
    if any(load.named() for load in loads):
        beside += load_before(first, second)
    out = [*about('before', first), *about('after', second)]
    for load in loads:
        out += ['', *load.text(beside)]
    out += ['', 'A start\'s value is the median of its runs, of their percentiles too, and a '
            'side\'s the mean of its starts. A difference is without what the computer became '
            'slower or faster by meanwhile.']
    if any(any(line.tools) for load in loads for line in load.lines):
        out.append(LIMIT)
    whole = not any(load.no_verdict for load in loads)
    if whole:
        apart = any(line.main for load in loads for line in load.lines)
        out.append('Of 100 such pages about two equal servers one at most names a difference%s. %s'
                   % (', and one at most in its main line, the requests a second of %s'
                      % ' and '.join(dict.fromkeys(load.before.asked['scenario'] for load in loads
                                                   if load.lines[0].main)) if apart else '',
                      as_planned(planned, first, second)))
    return out, whole


def main():
    if '--help' in sys.argv or '-h' in sys.argv or len(sys.argv) == 1:
        print(__doc__.strip())
        return 0 if len(sys.argv) > 1 else 2
    try:
        lines, whole = page(sys.argv[1:])
    except Unreadable as why:
        print('compare: %s' % why, file=sys.stderr)
        return 2
    print('\n'.join(lines))
    return 0 if whole else 1


if __name__ == '__main__':
    sys.exit(main())
