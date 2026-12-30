"""The page of a baseline (suite.py): what each server did, and which differences are the servers'.

It is made from the kept files alone. Two servers are judged by compare.py, pair by pair, each pair
at 1 in 300, so that a page of three servers names a wrong difference in 1 of 100. A row that has no
number says why: it is never empty and never zero.
"""
import collections
import itertools
import statistics

import compare
import database
import warming

PAIR_RARE = 1 / 300
MOST_DISTURBED = 0.1  # of all runs; in quiet hours the load tool's threads waited in none of 12
TITLES = {'vtr': 'vtr', 'tokio': 'Tokio', 'aspnet': 'ASP.NET Core', 'hyperv': 'vtr on Hyper-V',
          'machine': 'vtr in a machine'}
WAYS = {'http1': 'HTTP/1.1', 'https': 'HTTPS', 'h2c': 'h2c', 'h2': 'HTTP/2', 'h3': 'HTTP/3'}
SHARES = (25, 50, 75)
NEAR = 0.05  # of the server's processors, and a tenth of the share at most: how far a row may be
# What the load tool doubts of a row at a share that is none at that share.
NOT_HELD, OFF_ITS_SHARE = 'rate not held', 'not the share asked for'
COMMON = 'common'  # the row at one rate for all servers
WHO = {'server': 'the server', 'databases': 'the databases', 'tool': 'the load tool'}
# Which lines of compare.py's are judged: chosen here, before there are numbers.
AT_FULL_LOAD = ('requests a second', "server's memory")
TRIAL = ('A TRIAL (--try), to see whether everything works: its loads lasted a second, so its '
         'numbers mean nothing.',
         'The rates below were not looked for, and nobody asked whether the servers do what the '
         'contract says.')
AT_ONE_RATE = ('P50', 'P90', 'P99', "server's CPU")


def share_row(share, way):
    return 'share%d-%s' % (share, way)


def share_rows(ways):
    return [share_row(share, way) for way in ways for share in SHARES]


class Kept:
    """What a folder holds. `starts` has a list for each server, one entry for each turn: None for
    one that was not made yet, else {'rows': {row: file}, 'failed': text, 'busy': text}. `without`
    has the reason of (server, row) for what cannot be measured; a row None is all of the
    server's."""

    def __init__(self, servers, ways, division, connections, row):
        self.servers, self.ways, self.division = servers, ways, division
        self.connections, self.row = connections, row  # what they were asked (suite_rows.py)
        self.starts = {name: [] for name in servers}
        self.without = {}
        self.about = {}  # of a server the lines on its settings, and on who judged it
        self.tree = {}  # of built.checked_out(), when the first start was made
        self.tuned = False  # whether a file had the servers' settings (suite.py --settings)
        self.trial = False  # whether it was only to see that it works (suite.py --try)
        self.said = []  # lines for the end of the page

    def why_not(self, name, row):
        """Why a row of a server has no number; empty: it has one."""
        for key in ((name, None), (name, row)):
            if key in self.without:
                return self.without[key]
        starts = self.starts[name]
        failed = [start['failed'] for start in starts if start and start['failed']]
        if failed:
            why, count = collections.Counter(failed).most_common(1)[0]
            return 'in %d of %d starts %s' % (count, len(starts), why)
        done = sum(start is not None for start in starts)
        if done < len(starts):
            return '%d of %d starts; the same command goes on' % (done, len(starts))
        if missing := [its for start in starts if (its := missing_in(start, row))]:
            return 'in %d of %d starts %s' % (len(missing), len(starts), missing[0])
        return self.other_share(name, row) if starts else 'no start of it was asked for'

    def other_share(self, name, row):
        """Why a row at a share of the server's processors is none at that share; empty: it is, or
        it is another row."""
        wanted = next((share for share in SHARES
                       if row.startswith(share_row(share, '')) and not self.trial), None)
        used = side(self, name, row).seen('server_share') if wanted else []
        if not used:
            return ''
        if behind := sum(NOT_HELD in file['loads'][0]['doubts'] for file in self.files(name, row)):
            return 'in %d of %d starts the rate that was found for %d %% was not held' % (
                behind, len(used), wanted)
        # As the load tool's share_may_move() of report.cpp has it.
        if abs(statistics.fmean(used) - wanted / 100) <= min(wanted / 1000, NEAR):
            return ''
        return 'it used %s of them%s, at the rate that was found for %d %%' % (
            compare.share_text(statistics.fmean(used)),
            ' in the mean of the starts' if len(used) > 1 else '', wanted)

    def files(self, name, row):
        return [start['rows'][row] for start in self.starts[name]]


def missing_in(start, row):
    file = start['rows'].get(row)
    if file is None:
        return 'it was not run'
    load = file['loads'][0]
    return '' if load['runs'] else load['missing'] or 'no run ended'


def side(kept, name, row):
    """The start's numbers of one row, as compare.py reads them."""
    return compare.Side([file['loads'][0] for file in kept.files(name, row)])


def not_full(its):
    """In how many starts of a row at full load nobody was full, when the server was not in most;
    0: it was, or nobody knows, or compare.py says who was in its place."""
    others = [load['full'] for load in its.loads if load['full'] not in ('', 'server')]
    if 2 * len(others) <= len(its.loads) or its.full_before_the_server():
        return 0
    return others.count('elsewhere')


def merged(kept, name, rows):
    """One file for each start, with the loads of all these rows."""
    out = []
    for start in kept.starts[name]:
        files = [start['rows'][row] for row in rows]
        first = min(files, key=lambda file: file['at'])
        out.append({**first, 'loads': [file['loads'][0] for file in files]})
    return out


def keep(asked, line):
    return line.name in (AT_ONE_RATE if asked['rate'] else AT_FULL_LOAD)


class Pair:
    """Two servers beside each other, by the rows that both have. The one that answered more is the
    second, so that its lines say "more"."""

    def __init__(self, kept, one, other):
        self.names = one, other
        self.rows = [row for row in [*kept.ways, COMMON]
                     if not kept.why_not(one, row) and not kept.why_not(other, row)]
        self.loads, self.beside, self.no_verdict = {}, [], ''
        if not self.rows:
            self.no_verdict = 'no row was measured of both'
            return
        first, second = (merged(kept, name, self.rows) for name in self.names)
        try:
            loads = compare.compared(first, second, PAIR_RARE, keep)
        except compare.Unreadable as why:
            self.no_verdict = str(why)
            return
        self.loads = dict(zip(self.rows, loads, strict=True))
        for row in kept.ways:
            idle = [TITLES[name] for name in self.names
                    if row in self.loads and not_full(side(kept, name, row))]
            if idle and not self.loads[row].no_verdict:
                self.loads[row].no_verdict = '%s could have done more' % ' and '.join(idle)
        self.beside = compare.not_alike(first, second)

    def why_none(self):
        """Why no row has a verdict, when it is the same for all; empty: it is not."""
        whys = {load.no_verdict for load in self.loads.values()} or {self.no_verdict}
        return whys.pop() if len(whys) == 1 else ''

    def line(self, row, name):
        load = self.loads.get(row)
        return next((line for line in load.lines if line.name == name), None) if load else None

    def said(self, row, name):
        """The verdict on a line, for a table."""
        if self.no_verdict:
            return 'no verdict: ' + self.no_verdict
        load, line = self.loads.get(row), self.line(row, name)
        if load is None or line is None:
            return 'no verdict: not measured of both'
        if load.no_verdict:
            return 'no verdict: ' + load.no_verdict
        return line.verdict()

    def sentence(self, row):
        """On the requests a second."""
        one, other = (TITLES[name] for name in self.names)
        line = self.line(row, 'requests a second')
        if self.no_verdict or line is None or self.loads[row].no_verdict or not line.named():
            return '%s and %s: %s.' % (one, other, self.said(row, 'requests a second'))
        if line.change < 0:  # told of the one that has more
            one, other, more = other, one, 1 / (1 + line.change)
        else:
            more = 1 + line.change
        if more >= 2:
            return '%s answers %.1f times as many requests a second as %s.' % (other, more, one)
        return '%s answers %s more requests a second than %s.' % (
            other, compare.percent_text(more - 1), one)


def pairs_of(kept, row):
    """Each two servers that have the row, the slower one first."""
    there = [name for name in kept.servers if not kept.why_not(name, row)]
    there.sort(key=lambda name: compare.mean(side(kept, name, row).rates() or [0]))
    return [Pair(kept, one, other) for one, other in itertools.combinations(there, 2)]


def table(*rows):
    """Lines with their columns under each other, the first to the left and the last as it is."""
    widths = [max(map(len, column)) for column in zip(*rows, strict=True)][:-1]
    for row in rows:
        cells = [cell.rjust(width) for cell, width in zip(row, widths, strict=False)]
        cells[0] = row[0].ljust(widths[0])
        yield ('  ' + '   '.join([*cells, row[-1]])).rstrip()


def full_text(kept, row):
    """Who could do no more in most starts, when that is not the server itself in each."""
    told = {}
    for name in kept.servers:
        if kept.why_not(name, row):
            continue
        its = side(kept, name, row)
        who, count = collections.Counter(load['full'] for load in its.loads).most_common(1)[0]
        most = count * 2 > len(its.loads)
        told[name] = its.full_before_the_server() or (WHO.get(who, 'nobody') if most else 'mixed')
    if len(set(told.values())) == 1:
        return next(iter(told.values()))
    return '; '.join('%s: %s' % (TITLES[name], text) for name, text in told.items()) or '-'


def full_load(kept, notes):
    """The requests a second by each way, and why some are missing."""
    def cell(name, row):
        if why := kept.why_not(name, row):
            notes[name, why].append(WAYS[row])
            return 'not measured'
        its = side(kept, name, row)
        return of_starts(its.rates(), compare.rate_text) + (', NOT FULL' if not_full(its) else '')
    yield 'Requests a second at full load%s:' % (
        ', the mean of the starts (the lowest to the highest)'
        if any(len(starts) > 1 for starts in kept.starts.values()) else '')
    yield from table(['', *(TITLES[name] for name in kept.servers), 'who was full'],
                     *([WAYS[row], *(cell(name, row) for name in kept.servers),
                        full_text(kept, row)] for row in kept.ways))
    yield from idle_servers(kept)


def of_starts(values, text):
    """Their mean, and from where to where they went when there are several."""
    return text(compare.mean(values)) + (
        ' (%s to %s)' % (text(min(values)), text(max(values))) if len(values) > 1 else '')


def idle_servers(kept):
    """What is known of a server that was not full, though it got as many requests as it took."""
    for name in kept.servers:
        for row in kept.ways:
            if kept.why_not(name, row) or not (count := not_full(its := side(kept, name, row))):
                continue
            seen = [(what, its.seen(part)) for what, part in (
                ('the server', 'server_share'),
                ('the busiest of its threads', 'server_busiest_thread'),
                ('the databases', 'databases_share'))]
            yield ('%s: by %s that is NOT its full load. In %d of %d starts nobody was full, so '
                   'something held it up. Of their processors used: %s.' % (
                       TITLES[name], WAYS[row], count, len(its.loads), ', '.join(
                           '%s %s' % (what, compare.share_text(statistics.fmean(used)))
                           for what, used in seen if used)))
            if lines := sum('the server stood in line' in load['doubts'] for load in its.loads):
                yield ('  In %d of them its threads stood in line for a processor: other programs '
                       'were there, or its own threads for each other.' % lines)


def still_faster(kept):
    """The servers whose warm-up ended at its longest time."""
    for name in kept.servers:
        its = [start['warm-up'] for start in kept.starts[name] if start and 'warm-up' in start]
        if climbing := [each['seconds'] for each in its if not each['steady']]:
            yield ('%s WAS STILL GETTING FASTER when its warm-up ended, after %d s of load, in %d '
                   'of %d starts: it can do more than its numbers say.' % (
                       TITLES[name], max(climbing), len(climbing), len(its)))


def warm_ups(kept):
    """How long each server took to become as fast as it is."""
    if kept.trial:
        return
    took = {name: [start['warm-up']['seconds'] for start in kept.starts[name]
                   if start and 'warm-up' in start] for name in kept.servers}
    if any(took.values()):
        yield ('Each start began with full load that is not in the numbers, until the server had '
               'gained less than %.0f %% in %d s. That took: %s.' % (
                   100 * warming.FASTER, warming.PIECE * warming.QUIET, ', '.join(
                       '%s %.0f s%s' % (
                           TITLES[name], statistics.mean(its), '' if min(its) == max(its) else
                           ' in the mean (%d s to %d s)' % (min(its), max(its)))
                       for name, its in took.items() if its)))
    waited = [start['warm-up']['disturbed'] for starts in kept.starts.values()
              for start in starts if start and 'warm-up' in start]
    if any(waited):
        yield ('In %d of %d starts other programs were on the load tool\'s processors at the end '
               'of that, so it may have ended too soon.' % (sum(waited), len(waited)))


def orders(kept):
    """5 of 100 requests write an order, so a faster server has larger tables."""
    written = {name: [max(file['shop']['new_orders'] for file in start['rows'].values()
                          if file.get('shop')) for start in kept.starts[name]
                      if start and any(file.get('shop') for file in start['rows'].values())]
               for name in kept.servers}
    if any(map(any, written.values())):
        yield ('Each start began with %s orders in the database. Before its last row its clients '
               'had made so many more: %s. A faster server gets more of them.' % (
                   '{:,}'.format(database.FIRST_ORDERS), ', '.join(
                       '%s %s' % (TITLES[name], '{:,}'.format(round(statistics.mean(its), -3)))
                       for name, its in written.items() if its)))


def median_time(kept, name, row, per_mille):
    times, longer, why = side(kept, name, row).times(per_mille)
    return why or ('> ' if longer else '') + compare.time_text(compare.mean(times))


def rate_row(kept, name, row, notes, what):
    """P50, P90, P99, the server's CPU and the processor time for a request, at a set rate."""
    if why := kept.why_not(name, row):
        notes[name, why].append(what)
        return ['not measured', '', '', '', '', '']
    its = side(kept, name, row)
    used = its.seen('server_share')
    rate = statistics.median(its.rates())
    asked = its.asked['rate']
    cells = [compare.rate_text(rate) + ('' if rate > 0.99 * asked else ' of %s that were asked'
                                        % compare.rate_text(asked))]
    cells += [median_time(kept, name, row, place) for place in (500, 900, 990)]
    if not used:
        return [*cells, '-', '-']
    processors = kept.files(name, row)[0]['server']['processors']
    return [*cells, compare.share_text(statistics.fmean(used)),
            compare.time_text(round(1e9 * statistics.fmean(used) * processors / max(rate, 1)))]


RATE_HEAD = ['requests a second', 'P50', 'P90', 'P99', "server's CPU", 'CPU for a request']


def at_rates(kept, way, notes):
    yield 'Times by %s, all servers at the same rate:' % WAYS[way]
    yield from table(['', *RATE_HEAD], *(
        [TITLES[name], *rate_row(kept, name, COMMON, notes, 'the same rate')]
        for name in kept.servers))
    yield ''
    yield ('Times at a share of the server\'s processors. The rates differ, so these say how a '
           'server\'s times grow and not which server is faster.')
    for each in kept.ways:
        yield 'By %s:' % WAYS[each]
        yield from table(['', *RATE_HEAD], *(
            ['%s, %d %%' % (TITLES[name], share), *rate_row(
                kept, name, share_row(share, each),
                # That a server lacks the way is said once, by the row at full load.
                collections.defaultdict(list) if (name, each) in kept.without else notes,
                '%d %% of its processors by %s' % (share, WAYS[each]))]
            for name in kept.servers for share in SHARES))


def memory(kept, way):
    for name in kept.servers:
        if not kept.why_not(name, way):
            seen = side(kept, name, way).seen('server_memory')
            if seen:
                yield [TITLES[name], of_starts(seen, compare.size_text)]


def verdicts(pairs, rows):
    beside = {tuple(pair.beside) for pair in pairs}
    for pair in pairs:
        title = '%s beside %s:' % (TITLES[pair.names[1]], TITLES[pair.names[0]])
        if why := pair.why_none():
            yield '%s no verdict: %s.' % (title, why)
            continue
        yield title
        cells = []
        for row in rows:
            if row not in pair.loads:
                continue
            what = 'the same rate' if row == COMMON else WAYS[row]
            load = pair.loads[row]
            if load.no_verdict:
                cells.append([what, 'no verdict: ' + load.no_verdict])
                continue
            cells += [['%s, %s' % (what, line.name), line.verdict()] for line in load.lines]
        yield from table(*cells)
        if pair.beside and len(beside) > 1:
            yield '  Not alike either, and may be why: %s.' % '; '.join(pair.beside)
    if len(beside) == 1 and (same := beside.pop()):
        yield 'Not alike either, and may be why: %s.' % '; '.join(same)


def programs(kept):
    """What each number is of, from the first file of each server."""
    told = set()
    for name in kept.servers:
        file = next((file for start in kept.starts[name] if start
                     for file in start['rows'].values()), None)
        if file is None:
            continue
        # vtr's own build notes nothing beside its programs, and makes the load tool too.
        made = file['server'].get('made_from', {}).get('compilers') or file['tool'].get(
            'made_from', {}).get('compilers') or ['compiler not known']
        threads = file['server']['threads']
        yield '%s: %s, %d thread%s' % (TITLES[name], '; '.join(made), threads, 's' * (threads != 1))
        yield from ('  ' + line for line in kept.about.get(name, ()))
        shop = file.get('shop') or {}
        told.add('%s, %d processors, %s; PostgreSQL %s, memcached %s' % (
            file['on']['processor'], file['on']['processors'], file['on']['system'],
            shop.get('postgres'), shop.get('memcached')))
    if kept.tree.get('commit'):
        told.add('All built from the commit %s%s.' % (
            kept.tree['commit'][:12],
            ', with files that were changed since' if kept.tree.get('changed') else ''))
    yield from sorted(told)


def disturbed(kept):
    """In how many runs of all the load tool's threads waited for a processor. They have their own,
    so other programs were on them. (A server's threads also wait for each other.)"""
    loads = [file['loads'][0] for starts in kept.starts.values() for start in starts if start
             for file in start['rows'].values()]
    return sum('the tool stood in line' in load['doubts'] for load in loads), len(loads)


def reconnects(kept):
    """After how many requests a server ends its connections, when it does."""
    for name in kept.servers:
        for row in kept.ways:
            if kept.why_not(name, row):
                continue
            runs = [run for load in side(kept, name, row).loads for run in load['runs']]
            made = sum(run['new_connections'] for run in runs)
            if made:
                yield ('%s: by %s its clients connected anew once in %s requests%s, and that is in '
                       'its numbers.' % (
                           TITLES[name], WAYS[row], '{:,}'.format(round(sum(
                               run['ended_in_time'] for run in runs) / made)),
                           '' if row in ('http1', 'h2c') else ', each time with a TLS handshake'))


def plain_settings(kept):
    """What the page says near its top when nobody looked for the servers' best settings."""
    return [] if kept.tuned else [
        'NOT with their best settings: nobody looked for them (connections.py looks, and '
        '--settings takes what it finds).']


def why_no_pair(pairs):
    """Why there is no verdict, when that is the same for all; empty: it is not."""
    none = {pair.why_none() for pair in pairs}
    return none.pop() if len(none) == 1 else ''


def beginning(kept, pairs=None):
    """The page's first lines: who answers more, and what the servers were asked."""
    main = kept.ways[0]
    pairs = pairs_of(kept, main) if pairs is None else pairs
    waited, loads = disturbed(kept)
    out = []
    if kept.trial:
        out = [*TRIAL, '']
    elif waited > MOST_DISTURBED * loads:
        out = ['THESE NUMBERS SAY NOTHING ABOUT THE SERVERS: in %d of %d runs other programs were '
               'on the load tool\'s processors. Measure again on a quiet computer.' % (
                   waited, loads), *plain_settings(kept), '']
    none = why_no_pair(pairs)  # it is said once
    first = ['No verdict on these servers: %s.' % none] if none else [
        pair.sentence(main) for pair in reversed(pairs)] or [
            'No two servers were measured, so there is nothing to compare.']
    out += [first[0], *([] if out else plain_settings(kept)), *first[1:]]
    out += ['%s is not in this comparison: %s.' % (TITLES[name], why)
            for name in kept.servers if (why := kept.why_not(name, main))]
    count = len(next(iter(kept.starts.values()), []))
    return [*out, '(`%s` by %s, %s connections%s, %s of each server%s.)' % (
        kept.row.scenario, WAYS[main], '{:,}'.format(kept.connections),
        ' with %d at once on each' % kept.row.at_once if kept.row.at_once > 1 else '',
        'one start' if count == 1 else '%d starts' % count, '' if count == 1 else ' in turns')]


def page(kept):
    """Its lines."""
    main, rates_way = kept.ways[0], rates_by(kept.ways)
    notes = collections.defaultdict(list)
    pairs = pairs_of(kept, main)
    out = [*beginning(kept, pairs), '']
    out += full_load(kept, notes)
    out += still_faster(kept)
    out += reconnects(kept)
    out += ['', *at_rates(kept, rates_way, notes)]
    out += ['', 'Memory at the end of a run by %s:' % WAYS[main],
            *table(*memory(kept, main))]
    if notes:
        out += ['', 'Not measured:']
        out += ['  %s, %s: %s' % (TITLES[name], ', '.join(rows), why)
                for (name, why), rows in notes.items()]
    if pairs and not why_no_pair(pairs):
        out += ['', 'Which differences are the servers\' own:',
                *verdicts(pairs, [*kept.ways, COMMON])]
        out += ['', 'Of 100 such pages about equal servers one at most names a difference in the '
                'requests a second, and one at most in the other lines.']
    busy = ['%s %d: %s' % (TITLES[name], i + 1, start['busy'])
            for name in kept.servers for i, start in enumerate(kept.starts[name])
            if start and start['busy']]
    if busy:
        out += ['', 'Other programs computed before these starts: %s.' % '; '.join(busy)]
    out += ['', kept.division, *warm_ups(kept), *orders(kept), *programs(kept), *kept.said]
    return out


def rates_by(ways):
    """The way of the row at one rate for all: by TLS, as people are served, when it is there."""
    return 'https' if 'https' in ways else ways[0]
