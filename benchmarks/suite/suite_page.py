"""The page of a baseline (suite.py): what each server did, and which differences are the servers'.

It is made from the kept files alone. Two servers are judged by compare.py, pair by pair, each pair
at 1 in 300, so that a page of three servers names a wrong difference in 1 of 100. A row that has no
number says why: it is never empty and never zero.
"""
import collections
import itertools
import statistics

import compare

PAIR_RARE = 1 / 300
MOST_DISTURBED = 0.1  # of all runs; in quiet hours the load tool's threads waited in none of 12
TITLES = {'vtr': 'vtr', 'tokio': 'Tokio', 'aspnet': 'ASP.NET Core'}
WAYS = {'http1': 'HTTP/1.1', 'https': 'HTTPS', 'h2c': 'h2c', 'h2': 'HTTP/2', 'h3': 'HTTP/3'}
SHARES = (25, 50, 75)
COMMON = 'common'  # the row at one rate for all servers
WHO = {'server': 'the server', 'databases': 'the databases', 'tool': 'the load tool'}
# Which lines of compare.py's are judged: chosen here, before there are numbers.
AT_FULL_LOAD = ('requests a second', "server's memory")
AT_ONE_RATE = ('P50', 'P90', 'P99', "server's CPU")


def share_row(share):
    return 'share%d' % share


class Kept:
    """What a folder holds. `starts` has a list for each server, one entry for each turn: None for
    one that was not made yet, else {'rows': {row: file}, 'failed': text, 'busy': text}. `without`
    has the reason of (server, row) for what cannot be measured; a row None is all of the
    server's."""

    def __init__(self, servers, ways, division, connections):
        self.servers, self.ways, self.division = servers, ways, division
        self.connections = connections
        self.starts = {name: [] for name in servers}
        self.without = {}
        self.about = {}  # of a server the lines on its settings, and on who judged it
        self.tree = {}  # of built.checked_out(), when the first start was made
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
        return '' if starts else 'no start of it was asked for'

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
        self.beside = compare.not_alike(first, second)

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
        rates = side(kept, name, row).rates()
        return '%s (%s to %s)' % tuple(map(compare.rate_text, (
            compare.mean(rates), min(rates), max(rates))))
    yield 'Requests a second at full load, the mean of the starts (the lowest to the highest):'
    yield from table(['', *(TITLES[name] for name in kept.servers), 'who was full'],
                     *([WAYS[row], *(cell(name, row) for name in kept.servers),
                        full_text(kept, row)] for row in kept.ways))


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
    yield ('Times by %s at a share of the server\'s processors. The rates differ, so these say how '
           'a server\'s times grow and not which server is faster:' % WAYS[way])
    yield from table(['', *RATE_HEAD], *(
        ['%s, %d %%' % (TITLES[name], share),
         *rate_row(kept, name, share_row(share), notes, '%d %% of its processors' % share)]
        for name in kept.servers for share in SHARES))


def memory(kept, way):
    for name in kept.servers:
        if not kept.why_not(name, way):
            seen = side(kept, name, way).seen('server_memory')
            if seen:
                yield [TITLES[name], '%s (%s to %s)' % tuple(map(compare.size_text, (
                    compare.mean(seen), min(seen), max(seen))))]


def verdicts(pairs, rows):
    for pair in pairs:
        yield '%s beside %s:' % (TITLES[pair.names[1]], TITLES[pair.names[0]])
        if pair.no_verdict:
            yield '  no verdict: %s' % pair.no_verdict
            continue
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
        if pair.beside:
            yield '  Not alike either, and may be why: %s.' % '; '.join(pair.beside)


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


def page(kept):
    """Its lines."""
    main, rates_way = kept.ways[0], rates_by(kept.ways)
    notes = collections.defaultdict(list)
    pairs = pairs_of(kept, main)
    waited, loads = disturbed(kept)
    out = ['THESE NUMBERS SAY NOTHING ABOUT THE SERVERS: in %d of %d runs other programs were on '
           'the load tool\'s processors. Measure again on a quiet computer.' % (waited, loads),
           ''] if waited > MOST_DISTURBED * loads else []
    out += [pair.sentence(main) for pair in reversed(pairs)] or [
        'No two servers were measured, so there is nothing to compare.']
    out += ['%s is not in this comparison: %s.' % (TITLES[name], why)
            for name in kept.servers if (why := kept.why_not(name, main))]
    count = len(next(iter(kept.starts.values()), []))
    out += ['(`browse` by %s, %d connections, %s of each server%s.)' % (
        WAYS[main], kept.connections, 'one start' if count == 1 else '%d starts' % count,
        '' if count == 1 else ' in turns'), '']
    out += full_load(kept, notes)
    out += reconnects(kept)
    out += ['', *at_rates(kept, rates_way, notes)]
    out += ['', 'Memory at the end of a run by %s:' % WAYS[main],
            *table(*memory(kept, main))]
    if notes:
        out += ['', 'Not measured:']
        out += ['  %s, %s: %s' % (TITLES[name], ', '.join(rows), why)
                for (name, why), rows in notes.items()]
    if pairs:
        out += ['', 'Which differences are the servers\' own:',
                *verdicts(pairs, [*kept.ways, COMMON])]
        out += ['', 'Of 100 such pages about equal servers one at most names a difference in the '
                'requests a second, and one at most in the other lines.']
    busy = ['%s %d: %s' % (TITLES[name], i + 1, start['busy'])
            for name in kept.servers for i, start in enumerate(kept.starts[name])
            if start and start['busy']]
    if busy:
        out += ['', 'Other programs computed before these starts: %s.' % '; '.join(busy)]
    out += ['', kept.division, *programs(kept), *kept.said]
    return out


def rates_by(ways):
    """The way of the rows at a rate: by TLS, as people are served, when it is there."""
    return 'https' if 'https' in ways else ways[0]
