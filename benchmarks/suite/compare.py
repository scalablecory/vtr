#!/usr/bin/env python3
"""Two results of the load tool beside each other (load --result FILE).

  compare.py BEFORE AFTER
  compare.py BEFORE MORE_OF_BEFORE vs AFTER MORE_OF_AFTER   # runs of several files as one

Each value is the median of the runs, with the lowest and the highest. Where these ranges meet,
no difference is shown, however far apart the medians are. Where they do not, the page says how
often two sets of runs of one and the same server would look so: with 3 runs of each 1 time in 10,
with 5 runs of each 1 in 126. It also says what was not the same on both sides, and what the tool
doubted.

It ends with 0 when it could compare, whatever came out, and with 2 when it could not.
"""
import json
import math
import sys

FORMAT = 'vtr load result 1'  # load/result.hpp writes it: change both
# Settings that make another load of it, and what they are called.
SETTINGS = [('scenario', 'scenario'), ('count', 'rows'), ('protocol', 'protocol'), ('tls', 'TLS'),
            ('connections', 'connections'), ('at_once', 'requests at once'), ('rate', 'rate'),
            ('server_cpu', "share of the server's CPU"), ('seconds', 'seconds of a run'),
            ('headers', 'headers')]
SURE = 0.05  # a chance under this is no longer told as a doubt in the line itself
STEP = 1 / 128  # of a time, the most that a histogram rounds it up (load/histogram.hpp)
SAME = 'no difference shown'


class Unreadable(Exception):
    """The text is for a person."""


def read(name):
    try:
        with open(name, encoding='utf-8') as f:
            told = json.load(f)
        if told['format'] != FORMAT:
            raise Unreadable('%s has the form "%s", and this program reads "%s"'
                             % (name, told['format'], FORMAT))
        told['file'] = name
        return told
    except OSError as why:
        raise Unreadable('%s cannot be read: %s' % (name, why.strerror)) from why
    except (ValueError, KeyError, TypeError) as why:
        raise Unreadable('%s is no result of the load tool' % name) from why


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


def median(values):
    ordered = sorted(values)
    return (ordered[(len(ordered) - 1) // 2] + ordered[len(ordered) // 2]) / 2


def by_chance(first, second):
    """How often the ranges of so many and so many runs lie apart when nothing is different: two
    orders, of all in which they could have come."""
    return 2 / math.comb(first + second, first)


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


class Side:
    """The runs of one load, of one file or of several."""

    def __init__(self, loads):
        self.loads = loads
        self.asked = loads[0]['asked']
        self.runs = [run for load in loads for run in load['runs']]
        self.missing = next((load['missing'] for load in loads if load['missing']), '')

    def rate(self):
        return [run['done_in_time'] / self.asked['seconds'] for run in self.runs]

    def times(self, per_mille, call=None):
        """Of each run; and whether one of them may be longer."""
        found = []
        for run in self.runs:
            for its in [run] if call is None else run['calls']:
                if call is None or its['name'] == call:
                    found.append(within(its['latency'], per_mille))
        if len(found) != len(self.runs) or None in found:
            return [], False
        return [time for time, _ in found], any(longer for _, longer in found)

    def shares(self):
        shares = [run.get('server_share') for run in self.runs]
        return [] if None in shares else shares

    def doubts(self):
        return list(dict.fromkeys(doubt for load in self.loads for doubt in load['doubts']))


def verdict(first, second, more, less, step=0.0):
    """In words, what the runs of the second show against those of the first. Values that are read
    in steps of this size are apart when more than one step is between them."""
    if len(first) < 2 or len(second) < 2:
        return 'one run alone shows no difference'
    if (max(first) * (1 + step) >= min(second) and
            max(second) * (1 + step) >= min(first)):
        return SAME
    before, after = median(first), median(second)
    if before == 0:
        return 'something against nothing'
    change = after / before - 1
    text = '%s %% %s' % ('%.1f' % abs(change * 100) if abs(change) < 0.0995
                         else '%.0f' % abs(change * 100), more if change > 0 else less)
    chance = by_chance(len(first), len(second))
    return text if chance < SURE else '%s, or chance: 1 in %.0f' % (text, 1 / chance)


def cells(values, text, longer=False):
    if not values:
        return '-', ''
    one = ('> ' if longer else '') + text(median(values))
    return one, '' if len(values) == 1 else '%s to %s' % (text(min(values)), text(max(values)))


def rows_of(before, after):
    """(name, values before, values after, how they are written, words for more and less, whether
    one may be longer)"""
    yield ('requests a second', before.rate(), after.rate(), rate_text, 'more', 'fewer',
           (False, False))
    # Their share says how much of the server that took. It is no virtue to have more or less.
    yield ("server's CPU", before.shares(), after.shares(), share_text, 'more', 'less',
           (False, False))
    for name, per_mille in (('P50', 500), ('P90', 900), ('P99', 990)):
        (first, a), (second, b) = before.times(per_mille), after.times(per_mille)
        yield name, first, second, time_text, 'longer', 'shorter', (a, b)
    calls = [call['name'] for call in before.runs[0]['calls']]
    if len(calls) < 2 or [call['name'] for call in after.runs[0]['calls']] != calls:
        return
    for call in calls:
        for name, per_mille in (('P50', 500), ('P99', 990)):
            (first, a), (second, b) = before.times(per_mille, call), after.times(per_mille, call)
            yield (call + ' ' + name, first, second, time_text, 'longer', 'shorter', (a, b))


def setting_text(value):
    if isinstance(value, bool):
        return 'yes' if value else 'no'
    if isinstance(value, list):
        value = ', '.join(value)
    if isinstance(value, float):
        return '%g' % value
    return 'none' if value in (None, '') else str(value)


def other_load(before, after):
    """What was asked for that is not the same on both sides."""
    found = []
    for key, name in SETTINGS:
        first, second = before.asked.get(key), after.asked.get(key)
        if key == 'rate' and before.asked.get('server_cpu') and after.asked.get('server_cpu'):
            continue  # it was found, for each
        if first != second:
            found.append('%s: %s, and %s' % (name, setting_text(first), setting_text(second)))
    return found


def made_from(program):
    origin = program['made_from']
    if not origin.get('commit'):
        return 'from sources that nobody noted'
    return '%s%s, %s' % (origin['commit'][:12], ' with changes' if origin.get('changed') else '',
                         '; '.join(origin.get('compilers') or []) or 'compiler not known')


def about(side, files):
    """The lines that say what a side was."""
    for each in files:
        machine, server, tool = each['on'], each['server'], each['tool']
        yield '%s: %s' % (side, each['file'])
        yield '  %s, %s, %d processors, %s' % (each['began'], machine['processor'] or
                                               'processor not known', machine['processors'],
                                               machine['system'])
        yield '  load before it: %.1f' % machine['load_before']
        if server['name']:
            yield '  server: %s on %d processors with %d threads, %s' % (
                server['name'], server['processors'], server['threads'], made_from(server))
        else:
            yield '  server: not seen'
        yield '  tool: %d threads on %d processors, %s' % (tool['threads'], tool['processors'],
                                                           made_from(tool))


def not_alike(before, after):
    """What differs in the computers and the tool: then the server is not all that does."""
    kinds = [('processor', lambda f: f['on']['processor']),
             ('system', lambda f: f['on']['system']),
             ('processors of the server', lambda f: f['server']['processors']),
             ('processors of the tool', lambda f: f['tool']['processors']),
             ('threads of the tool', lambda f: f['tool']['threads']),
             ('sources of the tool', lambda f: (f['tool']['made_from'].get('commit'),
                                                f['tool']['made_from'].get('changed'))),
             ('compiler of the tool', lambda f: f['tool']['made_from'].get('compilers'))]
    return [name for name, of in kinds if len({repr(of(f)) for f in before + after}) > 1]


def table(before, after):
    """The lines of one load."""
    asked = before.asked
    title = asked['scenario'] or asked['address']
    if asked['rate'] and not asked.get('server_cpu'):
        title += ', %s requests a second' % rate_text(asked['rate'])
    if asked.get('server_cpu'):
        title += ", %d %% of the server's CPU" % asked['server_cpu']
    yield '%s, %s%s, %d connections, %d at once: %d and %d runs' % (
        title, asked['protocol'], ' by TLS' if asked['tls'] else '', asked['connections'],
        asked['at_once'], len(before.runs), len(after.runs))
    different = other_load(before, after)
    if different:
        yield 'THESE ARE NOT THE SAME LOAD. ' + '. '.join(different)
    for name, side in (('before', before), ('after', after)):
        if not side.runs:
            yield 'Nothing was measured %s: %s' % (name, side.missing or 'no run ended')
            return
    form = '%-28s%12s  %-22s%12s  %-22s%s'
    yield (form % ('', 'before', 'runs', 'after', 'runs', '')).rstrip()
    lines = 0
    for name, first, second, text, more, less, (a, b) in rows_of(before, after):
        if not first and not second:
            continue
        lines += 1
        said = verdict(first, second, more, less, STEP if text is time_text else 0.0) \
            if first and second else 'not known of both'
        if a or b:
            said += ' (> : some had no answer yet)'
        yield (form % (name[:28], *cells(first, text, a), *cells(second, text, b), said)).rstrip()
    expected = lines * by_chance(len(before.runs), len(after.runs))
    if min(len(before.runs), len(after.runs)) > 1 and expected > SURE:
        yield ('Of %d lines, %.1f would show a difference by chance alone%s.'
               % (lines, expected, '' if expected < 1 else ': take 5 runs or more of each'))
    for name, side in (('before', before), ('after', after)):
        if side.doubts():
            yield 'The tool doubts the numbers %s: %s' % (name, ', '.join(side.doubts()))
        wrong = sum(run['went_wrong'] for run in side.runs)
        if wrong:
            yield '%s requests went wrong %s, of %s' % (
                rate_text(wrong), name, rate_text(sum(run['asked'] for run in side.runs)))


def sides(words):
    names = [[], []]
    if 'vs' in words:
        at = words.index('vs')
        names = [words[:at], words[at + 1:]]
    elif len(words) == 2:
        names = [words[:1], words[1:]]
    if not names[0] or not names[1] or 'vs' in names[1]:
        raise Unreadable('which two? As in: compare.py before.json after.json, or '
                         'compare.py a.json b.json vs c.json d.json')
    if len(set(names[0] + names[1])) != len(names[0] + names[1]):
        raise Unreadable('one file is named twice, and its runs count once')
    return [[read(name) for name in side] for side in names]


def loads_of(files):
    """The loads of a side in their order, each with the runs of all its files."""
    count = {len(each['loads']) for each in files}
    if len(count) != 1:
        raise Unreadable('the files of one side do not have the same loads')
    out = []
    for loads in zip(*(each['loads'] for each in files), strict=True):
        side = Side(loads)
        for other in loads[1:]:
            different = other_load(side, Side([other]))
            if different:
                raise Unreadable('the files of one side do not have the same load. '
                                 + '. '.join(different))
        out.append(side)
    return out


def page(words):
    first, second = sides(words)
    before, after = loads_of(first), loads_of(second)
    if len(before) != len(after):
        raise Unreadable('%d loads before, and %d after' % (len(before), len(after)))
    yield from about('before', first)
    yield from about('after', second)
    different = not_alike(first, second)
    if different:
        yield 'Beside the server these differ, and may be why: ' + ', '.join(different) + '.'
    for one, other in zip(before, after, strict=True):
        yield ''
        yield from table(one, other)
    yield ''
    yield ('The runs of one file came one after another, of one start of its server. What changes '
           'from start to start, or from hour to hour, is not in their ranges.')


def main():
    if '--help' in sys.argv or '-h' in sys.argv or len(sys.argv) == 1:
        print(__doc__.strip())
        return 0 if len(sys.argv) > 1 else 2
    try:
        for line in list(page(sys.argv[1:])):
            print(line)
    except Unreadable as why:
        print('compare: %s' % why, file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
