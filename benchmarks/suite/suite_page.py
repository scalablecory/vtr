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
ENOUGH = compare.enough(PAIR_RARE)  # starts of each server for a verdict
MOST_DISTURBED = 0.1  # of all runs; in quiet hours the load tool's threads waited in none of 12
TITLES = {'vtr': 'vtr', 'tokio': 'Tokio', 'aspnet': 'ASP.NET Core', 'hyperv': 'vtr on Hyper-V',
          'machine': 'vtr in a machine'}
WAYS = {'http1': 'HTTP/1.1', 'https': 'HTTPS', 'h2c': 'h2c', 'h2': 'HTTP/2', 'h3': 'HTTP/3'}
SHARES = (25, 50, 75)
NEAR = 0.05  # of the server's processors, and a tenth of the share at most: how far a row may be
# What the load tool doubts of a row at a share that is none at that share.
NOT_HELD, OFF_ITS_SHARE = 'rate not held', 'not the share asked for'
# How the load tool begins when a server is full at less than a share (not_reached_text() in
# load/report.cpp): a result about the server, not a row that failed.
NOT_REACHED = 'not reached: '
WAY_FULL = 'the way to the machine was full'  # way_text() there: no server's limit
WAY_IS = ('%s: that is a limit of Hyper-V\'s network on this computer, and says nothing of the '
          'server.' % WAY_FULL.capitalize())
NOBODY_FULL = 'nobody was full'  # nobody_full_text() there: no limit at all
NOBODY_IS = ('%s: no core of the machine was full, and nobody knows yet where the requests '
             'waited; that is an open question about vtr or Hyper-V, and no limit that was found.'
             % NOBODY_FULL.capitalize())
TOOL_LIMIT = 'the load tool was the limit'  # share_cell.name_the_tool()
TOOL_IS = ('%s: its threads were busy before the machine was, so the machine can do at least what '
           'is said there, and nobody knows how much more. More --tool-threads would tell, where '
           'there are cores for them.' % TOOL_LIMIT.capitalize())
# What the page says of a share that was not reached for no limit of the server's.
NOT_THE_SERVERS = {WAY_FULL: WAY_IS, NOBODY_FULL: NOBODY_IS, TOOL_LIMIT: TOOL_IS}
COMMON = 'common'  # the row at one rate for all servers
WHO = {'server': 'the server', 'databases': 'the databases', 'tool': 'the load tool'}
WAYS_ARE = {'http1': 'HTTP/1.1 has no encryption', 'https': 'HTTPS is HTTP/1.1 with TLS',
            'h2c': 'h2c is HTTP/2 without encryption', 'h2': 'HTTP/2 has TLS',
            'h3': 'HTTP/3 has TLS'}
# Rows of a server that say nothing beside the others', until what is missing is there.
APART_MARK = 'NOT TO COMPARE'
APART = {('vtr', 'cached-queries'): (
    'this test asks for a cache library, and vtr has none yet. Its cache here was written by hand '
    'for this server and this test')}
# Which lines of compare.py's are judged: chosen here, before there are numbers.
AT_FULL_LOAD = ('requests a second', "server's memory")
TRIAL = ('A TRIAL (--try), to see whether everything works: its loads were short, so its '
         'numbers mean nothing.',
         'The rates for 25, 50 and 75 % are placeholders, the same for all servers, but for one '
         'way of each server where it was tried whether they can be looked for.')
AT_ONE_RATE = ('P50', 'P90', 'P99', "server's CPU")


def share_row(share, way):
    return 'share%d-%s' % (share, way)


def share_rows(ways):
    return [share_row(share, way) for way in ways for share in SHARES]


def common_of(rates):
    """The rate that every server holds, whose it is, and at which share of its processors that one
    does it: (rate, name, share), or None. `rates` has {share: rate, or why there is none} of each
    server. It is the slowest one's at 75 %, or at the highest share that was found for it."""
    most = [max((rate, name, int(share)) for share, rate in found.items() if isinstance(rate, int))
            for name, found in rates.items() if any(isinstance(it, int) for it in found.values())]
    return min(most, default=None)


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
        self.common = None  # common_of()
        self.about = {}  # of a server the lines on its settings, and on who judged it
        self.tree = {}  # of built.checked_out(), when the first start was made
        self.tuned = False  # whether a file had the servers' settings (suite.py --settings)
        self.trial = False  # whether it was only to see that it works (suite.py --try)
        self.repeated = []  # each start that failed and was made again, with the reason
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
        # As the load tool's share_may_move() of steady_rate.hpp has it.
        if abs(statistics.fmean(used) - wanted / 100) <= min(wanted / 1000, NEAR):
            return ''
        return 'it used %s of them%s, at the rate that was found for %d %%' % (
            compare.share_text(statistics.fmean(used)),
            ' in the mean of the starts' if len(used) > 1 else '', wanted)

    def apart(self, name):
        """Why a server's numbers of this row are not to be compared; empty: they are."""
        return APART.get((name, self.row.scenario), '')

    def titled(self, name):
        """Its name for the line of a table, with the mark of a number that stands apart."""
        return TITLES[name] + (', ' + APART_MARK if self.apart(name) else '')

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
        if apart := [name for name in self.names if kept.apart(name)]:
            self.no_verdict = "%s's number is not one to compare" % TITLES[apart[0]]
            return
        first, second = (merged(kept, name, self.rows) for name in self.names)
        try:
            loads = compare.compared(first, second, PAIR_RARE, keep,
                                     ['with ' + TITLES[name] for name in self.names])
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
    there.sort(key=lambda name: compare.mean(side(kept, name, row).rates()))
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
        return of_starts(its.rates(), compare.rate_text) + (
            ', NOT FULL' if not_full(its) else '') + (
                ', ' + APART_MARK if kept.apart(name) else '')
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
    parts = ('server_share', 'server_busiest_thread', 'databases_share')
    rows = []
    for name in kept.servers:
        for row in kept.ways:
            if kept.why_not(name, row) or not (count := not_full(its := side(kept, name, row))):
                continue
            in_line = sum('the server stood in line' in load['doubts'] for load in its.loads)
            rows.append(['%s, %s' % (TITLES[name], WAYS[row]),
                         *(compare.share_text(statistics.fmean(used)) if used else '-'
                           for used in map(its.seen, parts)),
                         *('%d of %d' % (each, len(its.loads)) for each in (count, in_line))])
    if rows:
        yield ('NOT FULL: neither the server nor the databases nor the load tool used all of its '
               'processors, so something held the server up, and it can do more than its number '
               'says. What was used of them, in how many starts it was so, and in how many the '
               "server's threads stood in line for a processor, behind other programs or each "
               'other:')
        yield from table(['', 'the server', 'its busiest thread', 'the databases', 'starts',
                          'in line'], *rows)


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
    its = side(kept, name, row)
    _, _, why = its.times(per_mille)
    return TOO_FEW if why else its.time_text(per_mille)


def rate_row(kept, name, row, notes, what):
    """P50, P90, P99, the server's CPU and the processor time for a request, at a set rate."""
    if why := kept.why_not(name, row):
        notes[name, why].append(what)
        return ['not reached' if why.startswith(NOT_REACHED) else 'not measured',
                '', '', '', '', '']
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
TOO_FEW = 'too few'


def at_rates(kept, way, notes):
    """All tables of times, with what their words mean."""
    tables = list(rate_tables(kept, way, notes))
    yield ('P50, P90 and P99 are the times within which 50, 90 and 99 of 100 requests had their '
           'whole answer, from the moment at which each was due.')
    if any(TOO_FEW in line for line in tables):
        yield ('"%s": a run had fewer requests than such a time takes: %s.' % (
            TOO_FEW, ', '.join('P%d takes %s' % (place / 10, '{:,}'.format(compare.LEAST[place]))
                               for place in (500, 900, 990))))
    if any(' < ' in line for line in tables):
        yield compare.LIMIT
    yield ''
    yield from tables


# Shares of 25 seconds in a row at 700 and at 1,650 requests a second by HTTP/1.1, on one processor
# of the project's Windows PC (WSL), 2026-12-30: a deviation of 4.1 and 4.8 points.
ASPNET_MOVES = (
    "ASP.NET Core's share also moves by itself when it is warm: at one rate it was some 4 to 5 "
    'points off its mean from one second to the next (standard deviation, one processor, on a '
    'computer that also did other work).')


def rate_tables(kept, way, notes):
    whose = ''
    if kept.common and not kept.trial:
        _, name, share = kept.common
        whose = ', that at which the slowest of them (%s) uses %d %% of its processors%s' % (
            TITLES[name], share, '' if share == SHARES[-1] else
            ', the highest share that was found for it')
    yield 'Times by %s, all servers at the same rate%s:' % (WAYS[way], whose)
    yield from table(['', *RATE_HEAD], *(
        [kept.titled(name), *rate_row(kept, name, COMMON, notes, 'the same rate')]
        for name in kept.servers))
    yield ''
    yield ('Times at the placeholders for 25, 50 and 75 %, which are not what the servers used.'
           if kept.trial else
           'Times while each server uses 25, 50 and 75 % of its own processors. Each server has '
           "its own rates, so these say how a server's times grow and not which server is faster.")
    if not kept.trial:
        yield ('A runtime that compiles its code while it runs, as .NET does, computes less for a '
               'request later on. So the rates were looked for on servers that had warmed up.')
        if 'aspnet' in kept.servers:
            yield ASPNET_MOVES
    for each in kept.ways:
        yield 'By %s:' % WAYS[each]
        yield from table(['', *RATE_HEAD], *(
            ['%s, %d %%' % (kept.titled(name), share), *rate_row(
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
                yield [kept.titled(name), of_starts(seen, compare.size_text)]


def verdicts(pairs, rows):
    beside = {tuple(pair.beside) for pair in pairs}
    for pair in pairs:
        title = '%s beside %s:' % (TITLES[pair.names[1]], TITLES[pair.names[0]])
        if why := pair.why_none():
            yield '%s no verdict: %s.' % (title, why)
            continue
        yield title
        cells, without = [], collections.defaultdict(list)
        for row in rows:
            if row not in pair.loads:
                continue
            what = 'the same rate' if row == COMMON else WAYS[row]
            load = pair.loads[row]
            if load.no_verdict:
                without[load.no_verdict].append(what)
                continue
            cells += [['%s, %s' % (what, line.name), line.verdict()] for line in load.lines]
        yield from table(*cells, *([', '.join(those), 'no verdict: ' + why]
                                   for why, those in without.items()))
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
        made = file['server' if name in ('tokio', 'aspnet') else 'tool'].get(
            'made_from', {}).get('compilers') or ['compiler not known']
        threads = file['server']['threads']
        yield '%s: %s, %d thread%s' % (TITLES[name], '; '.join(made), threads, 's' * (threads != 1))
        yield from ('  ' + line for line in kept.about.get(name, ()))
        shop = file.get('shop') or {}  # none of a row that asks no database
        told.add('%s, %d processors, %s%s' % (
            file['on']['processor'], file['on']['processors'], file['on']['system'],
            '; PostgreSQL %s, memcached %s' % (shop.get('postgres'), shop.get('memcached'))
            if shop.get('postgres') else ''))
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
    told = [pair for pair in reversed(pairs) if not any(map(kept.apart, pair.names))]
    first = ['No verdict on these servers: %s.' % none] if none else [
        pair.sentence(main) for pair in told] or [
            'No two servers were measured, so there is nothing to compare.']
    out += [first[0], *([] if out else plain_settings(kept)), *first[1:]]
    out += ['%s is not in this comparison: %s.' % (TITLES[name], why)
            for name in kept.servers if (why := kept.why_not(name, main))]
    out += ["%s's numbers are %s with the others': %s." % (TITLES[name], APART_MARK, why)
            for name in kept.servers if (why := kept.apart(name))]
    count = len(next(iter(kept.starts.values()), []))
    return [*out, '(`%s` by %s, %s connections%s, %s of each server%s.)' % (
        kept.row.scenario, WAYS[main], '{:,}'.format(kept.connections),
        ' with %d at once on each' % kept.row.at_once if kept.row.at_once > 1 else '',
        'one start' if count == 1 else '%d starts' % count, '' if count == 1 else ' in turns')]


def what_it_is(kept):
    """For somebody who has never seen the suite: who was asked for what, where and how."""
    file = next((file for starts in kept.starts.values() for start in starts if start
                 for file in start['rows'].values()), None)
    yield 'What was measured'
    yield ('  Servers: %s. Each is a program with the same calls, written on the platform that it '
           'is named after%s.' % (', '.join(TITLES[name] for name in kept.servers), (
               '; vtr is the project that made this page' if 'vtr' in kept.servers else '')))
    yield '  Requests: %s.' % kept.row.what
    if file:
        yield ('  Computer: %s, %s. The server had %d of its %d processors; the load tool and the '
               'databases had others of the same computer, so no network is in the numbers. A '
               "server's CPU in %% is of the %d that it had." % (
                   file['on']['processor'], file['on']['system'], file['server']['processors'],
                   file['on']['processors'], file['server']['processors']))
    yield '  Ways to ask: %s.%s' % (
        '; '.join(WAYS_ARE[way] for way in kept.ways), '' if len(kept.ways) == 1 else
        ' The lines above are of %s alone, the tables of all.' % WAYS[kept.ways[0]])
    yield ('  Full load: %s connections%s, each of which asks again as soon as it has its answer. '
           'At a set rate the requests come at random moments, as people do.' % (
               '{:,}'.format(kept.connections), '' if kept.row.at_once == 1 else
               ' with %d requests at once' % kept.row.at_once))
    yield ('  Full: who used all of its processors. Only where that was the server is its number '
           'the most that it can do; else it can do more.')
    yield '  Compare the servers within one line of a table, or at the same rate.'


def page(kept):
    """Its lines."""
    main, rates_way = kept.ways[0], rates_by(kept.ways)
    notes = collections.defaultdict(list)
    pairs = pairs_of(kept, main)
    out = [*beginning(kept, pairs), '', *what_it_is(kept), '']
    out += full_load(kept, notes)
    out += still_faster(kept)
    out += reconnects(kept)
    out += ['', *at_rates(kept, rates_way, notes)]
    out += ['', "The servers' memory at the end of the full load by %s:" % WAYS[main],
            *table(*memory(kept, main))]
    said = {why: '  %s, %s: %s' % (TITLES[why[0]], ', '.join(rows),
                                   why[1].removeprefix(NOT_REACHED))
            for why, rows in notes.items()}
    def kind(why):
        if not why.startswith(NOT_REACHED):
            return 'Not measured:'
        return next((title for words, title in NOT_THE_SERVERS.items()
                     if why.startswith(NOT_REACHED + words)), 'More than a server can use:')
    for title in ('More than a server can use:', *NOT_THE_SERVERS.values(), 'Not measured:'):
        lines = [line for (_, why), line in said.items() if kind(why) == title]
        out += ['', title, *lines] if lines else []
    if pairs and not why_no_pair(pairs):
        out += ['', 'Which differences are the servers\' own:',
                *verdicts(pairs, [*kept.ways, COMMON])]
        out += ['', 'If the servers were equal, at most 1 of 100 such pages would name a '
                'difference in the requests a second, and at most 1 of 100 one in the other lines.']
    busy = ['%s %d: %s' % (TITLES[name], i + 1, start['busy'])
            for name in kept.servers for i, start in enumerate(kept.starts[name])
            if start and start['busy']]
    if busy:
        out += ['', 'The computer was busy with other programs just before these starts: %s.' % (
            '; '.join(busy))]
    if kept.repeated:
        out += ['', 'These starts failed, and their turns were made again with every server. The '
                'numbers above are of the last try: %s.' % '; '.join(kept.repeated)]
    out += ['', kept.division, *warm_ups(kept), *orders(kept), *programs(kept), *kept.said]
    return out


def rates_by(ways):
    """The way of the row at one rate for all: by TLS, as people are served, when it is there."""
    return 'https' if 'https' in ways else ways[0]
