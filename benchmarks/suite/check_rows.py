"""The rows that suite_check.py tries: what each asks of the load tool and for how long, which of
them a server has, and what a machine is asked in their place."""
import textwrap

import suite
import suite_page
import suite_rows
import warming

WAYS = suite_page.WAYS
SHARES = ','.join(map(str, suite_page.SHARES))
CONNECTIONS = 32
# An answer of a machine on Hyper-V passes the switch, and with 32 under way the machine waited for
# them: it was 36 to 67 % full.
TO_FILL_A_MACHINE = 128
PATIENCE = 90  # seconds for one call of the load tool, but for the search of the shares
LOOKS = 14  # at most for a share; then two of four times the length (most_looks in load/share.hpp)
LONGEST_LOOK = 2  # seconds (look_seconds in load/shares.cpp); shorter when the run is
# At most for a run at a share that missed its mark (enough_looks and longer_looks in
# load/steady_rate.hpp; SECOND_TRY in suite_check.py).
MORE_LOOKS, LONGER_LOOKS = 8, 5
MOST_CONNECTIONS = 2000  # of a trial: as many as the row `connections` has
# Seconds from one look to the next: the connections are made anew. When the first packet of one is
# lost, HTTP/3 has it after five.
BETWEEN, BETWEEN_H3 = 2, 6


def steps_from(connections):
    """How often the load tool can give a server that waits more of them (load/share.hpp)."""
    steps = 0
    while connections < 512:
        connections, steps = min(4 * connections, 512), steps + 1
    return steps


class Row:
    """`asked` is a row of suite_rows.py, and `more` are options of the load tool beside its own.
    `on` is how many processors the server has, and `ways` are those that it is tried by, for so
    many `seconds`. `connections` is for an `asked` that does not say it, and with `fills` the
    load tool has a thread on each of its processors."""

    def __init__(self, asked, *more, title='%s', on=1, ways=None, seconds=1,
                 connections=CONNECTIONS, fills=False):
        self.title = title.replace('%s', asked.title)
        self.asked, self.on, self.seconds = asked, on, seconds
        self.ways = asked.ways if ways is None else ways
        self.more, self.connections, self.fills = more, connections, fills
        self.at_most = None  # seconds of a run that gets longer (lasting())

    @property
    def options(self):
        return [*self.asked.options(self.connections), *self.more]

    @property
    def shares(self):
        """Whether it is at shares of the server's processors."""
        return '--server-cpu' in self.more

    def patience(self, way, shares=len(suite_page.SHARES), machine=False):
        """The seconds after which the load tool hangs, that looks for so many shares, of a machine
        without an operating system or of a program."""
        if not self.shares:
            return PATIENCE
        # At full load twice; for each share the short looks, two longer ones and the run.
        look = min(self.seconds, LONGEST_LOOK)
        short, long, run = LOOKS, 2, self.seconds
        # A server that waits gets more connections, and with each number the search can begin anew.
        # Their first look is measured after a second.
        again = steps_from(self.connections)
        loads = (2 + short + long) * again
        seconds = (1 + 2 * look + short * look + long * 4 * look) * again
        if machine:
            # With each number, the first one too, it is looked at for longer, once and after a
            # second, and the search begins anew (look_longer() in load/shares.cpp).
            loads += (1 + short + long) * (again + 1)
            seconds += (1 + 4 * look + short * look + long * 4 * look) * (again + 1)
        if self.at_most:
            short, long, run = short + MORE_LOOKS, long + LONGER_LOOKS, self.at_most
        loads += 2 + shares * (short + long + 1)
        seconds += 2 * look + shares * (short * look + long * 4 * look + run)
        return seconds + loads * (BETWEEN_H3 if way == 'h3' else BETWEEN)

    def lasting(self, seconds, at_most):
        """The same for so many seconds, or up to `at_most` when the share moves by itself."""
        out = Row(self.asked, *self.more, '--seconds-at-most', str(at_most), on=self.on,
                  ways=self.ways, seconds=seconds, connections=self.connections, fills=self.fills)
        out.at_most = at_most
        return out

    def full(self):
        """Full load by the same calls, for a piece of a warm-up."""
        return Row(self.asked, on=self.on, ways=self.ways, seconds=warming.PIECE,
                   connections=self.connections, fills=self.fills)


def rows_of(asked):
    """All that is tried, by name: each row that suite.py measures, and those at a set rate."""
    alone = {name: Row(its, seconds=suite_rows.seconds_to_try(its.connections))
             for name, its in asked.items()}
    out = {
        **{name: its for name, its in alone.items() if name == its.asked.scenario},
        **{name + '-rate': Row(its, '--rate', '200', title='%s, 200 a second')
           for name, its in asked.items() if name == its.scenario and name != 'login'},
        # `me` asks the databases least: three servers share theirs here, and could not get to
        # 75 %. The search takes half a minute for each way.
        'shares': Row(asked['me'], '--server-cpu', SHARES, title='%s at ' + SHARES + ' %'),
        # The most connections are the last of their start: a server may still answer them when the
        # load has gone.
        **dict(sorted(((name, its) for name, its in alone.items() if name != its.asked.scenario),
                      key=lambda each: each[1].asked.connections * (each[1].asked.at_once == 1)))}
    return {**out,
            'two': Row(asked['browse'], title='%s, 2 processors', on=2),
            'two-rate': Row(asked['browse'], '--rate', '200', title='the same, 200 a second',
                            on=2),
            # Three servers beside each other have two processors each: it is a machine's row.
            **{name: Row(asked['me'], '--server-cpu', SHARES, ways=(), on=on,
                         title='%%s at %s %%, %d processors' % (SHARES, on))
               for name, on in (('shares-four', 4), ('shares-eight', 8))}}


ROWS = rows_of(suite_rows.ROWS)
# What is tried without --rows. Not the other one, which takes half of a computer with 16 cores.
USUAL = [row for row in ROWS if row != 'shares-eight']
# What a machine is asked instead: `cached-queries`, which it answers alone, so that nothing but its
# own work fills its time. 35 rows are what one segment holds. At full load over HTTP/1.1 on Hyper-V
# they filled 93 % of a processor, but 1 row 55 % and 100 rows (three segments) 67 %, with the
# machine asleep until the next request came: what kept these up is outside of it.
ROWS_OF_A_SEGMENT = 35
CACHED = 'cached-queries'
ALONE = CACHED, 'json', 'plaintext'  # what a machine answers without a database


def on_a_machine(scenario=CACHED, connections=TO_FILL_A_MACHINE, count=ROWS_OF_A_SEGMENT):
    """The rows of a machine; other values than these are for a trial (--scenario)."""
    rows = ' of %d rows' % count if scenario == CACHED else ''
    others = ', {:,} connections'.format(connections) if connections != TO_FILL_A_MACHINE else ''
    return {name: Row(suite_rows.ROWS[scenario], '--server-cpu', SHARES,
                      *(['--count', str(count)] if rows else []), on=on,
                      title='%%s%s at %s %%%s%s' % (rows, SHARES, more, others),
                      connections=connections, fills=True,
                      seconds=suite_rows.seconds_to_try(connections))
            for name, on, more in (('shares', 1, ''), ('shares-four', 4, ', 4 processors'),
                                   ('shares-eight', 8, ', 8 processors'))}


ON_A_MACHINE = on_a_machine()


def trial_of(said):
    """What a machine's shares are tried with instead of the usual, as the options say it; empty:
    the usual. Raises suite.Cannot for what is not possible, before anything starts."""
    out = {name: its for name in ('scenario', 'connections', 'count')
           if (its := getattr(said, name)) is not None}
    if out and not said.hyperv and not said.machine:
        raise suite.Cannot('--%s is for the shares of a machine alone (--hyperv or --machine)' %
                           next(iter(out)))
    if out.get('scenario', CACHED) not in ALONE:
        raise suite.Cannot('--scenario takes one that a machine answers without a database: ' +
                           ', '.join(ALONE))
    if not 1 <= out.get('connections', 1) <= MOST_CONNECTIONS:
        raise suite.Cannot('--connections takes 1 to {:,}'.format(MOST_CONNECTIONS))
    if not 1 <= out.get('count', 1) <= 500:
        raise suite.Cannot('--count takes 1 to 500')
    if 'count' in out and out.get('scenario', CACHED) != CACHED:
        raise suite.Cannot('--count is for %s alone' % CACHED)
    return out


def row_of(server, row):
    """What this server is asked for in the row of this name."""
    return (server in suite.MACHINES and ON_A_MACHINE.get(row)) or ROWS[row]


def cells_of(server, rows, ways, processors):
    """[(row, way, what is asked, why it cannot be)] of a server with so many processors for it at
    most; the last one is empty when it can. What no server has in a row is not among them."""
    out = []
    for row in ROWS:
        its = row_of(server, row)
        for way in ways if row in rows else ():
            if way in its.ways:
                why = suite.not_there(server, its.asked, way, its.on)
                if processors < its.on:
                    why = 'the server is to have %d processors, and there are %d for it here' % (
                        its.on, processors)
                out.append((row, way, its, why))
    return out


def list_text(servers, rows, ways, processors):
    """All rows, and how many cells a run of these asks."""
    every = [why for name in servers for *_, why in cells_of(name, rows, ways, processors)]
    return '\n'.join([
        *('%-22s %s' % (name, row_of(servers[0], name).title) for name in ROWS), '',
        'Cells that these options ask: %d; that cannot be asked: %d (%s; %d of %d rows; %s).' % (
            every.count(''), len(every) - every.count(''), ', '.join(servers), len(rows),
            len(ROWS), ', '.join(ways))])


def take_windows():
    """suite.take_windows(), and the rows as they can be there."""
    suite.take_windows()
    for row in ROWS.values():
        row.asked = suite_rows.on_windows(row.asked)


NOT_CROSSED = textwrap.wrap(
    'Not tried together, since that would take hours: a share of the processors with other calls '
    'than `me`; many connections, many requests at once, or 2 processors with '
    'other calls than `browse`. Shares of 4 processors are asked of a machine alone, and those of '
    '8 only by `--rows shares-eight`.', 96, break_on_hyphens=False)
