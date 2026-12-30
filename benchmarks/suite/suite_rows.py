"""What the suite's servers can be asked for: the one list for suite.py, which measures it, and for
suite_check.py, which tries whether all of it works."""
import dataclasses

import programs
import suite_page

EVERY = tuple(suite_page.WAYS)
SHOP = ('browse', 'browse-login', 'login', 'logout', 'me', 'products', 'product', 'buy', 'orders',
        'order')
NEW_SESSIONS = 0.05  # of the requests take a session that no cache has, once each (contract.md)


@dataclasses.dataclass(frozen=True)
class Row:
    """`scenario` is a name of the load tool. Of `connections` 0 means as many as the program that
    asks usually takes. `ways` are those that it is tried and measured by. `cold` is the part of
    the requests that take a session which no cache has, and `fastest` more requests a second than
    a server answers on a processor."""
    title: str
    scenario: str
    connections: int = 0
    at_once: int = 1
    ways: tuple = EVERY
    cold: float = NEW_SESSIONS
    fastest: int = 60_000

    def options(self, usual):
        """For the load tool."""
        return ['--scenario', self.scenario, '--connections', str(self.connections or usual),
                *(['--at-once', str(self.at_once)] if self.at_once > 1 else [])]

    @property
    def part(self):
        """Of conformance.py, whose cases these requests are."""
        return 'techempower' if self.scenario in programs.TECHEMPOWER else 'shop'

    @property
    def stores(self):
        """Whether its requests ask PostgreSQL."""
        return self.scenario not in ('plaintext', 'json', 'cached-queries')


def plain(name):
    if name in programs.TECHEMPOWER or name == 'login':
        return Row(name, name, cold=0)
    if name == 'logout':  # each ends a session, and that goes to the disk
        return Row(name, name, cold=1, fastest=10_000)
    return Row(name, name)


ROWS = {
    **{name: plain(name) for name in (*SHOP, *programs.TECHEMPOWER)},
    'connections': Row('browse, 2,000 connections', 'browse', connections=2000),
    'at-once': Row('browse, 32 at once on each', 'browse', connections=8, at_once=32),
    'many': Row('20,000 connections (Windows: 10,000)', 'browse', connections=20_000,
                ways=('http1', 'h2')),
}


def on_windows(row):
    """The same as it can be there: Windows has 16,384 ports for the connections from here, for all
    programs together."""
    return dataclasses.replace(row, connections=min(row.connections, 10_000))
