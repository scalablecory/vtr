"""What the suite's servers can be asked for: the one list for suite.py, which measures it, and for
suite_check.py, which tries whether all of it works."""
import dataclasses

import programs
import suite_page

EVERY = tuple(suite_page.WAYS)
SHOP = ('browse', 'browse-login', 'login', 'logout', 'me', 'products', 'product', 'buy', 'orders',
        'order')
NEW_SESSIONS = 0.05  # of the requests take a session that no cache has, once each (contract.md)
OF_TECHEMPOWER = "TechEmpower's test, in a run of our own: "
# Each scenario of contract.md and techempower.md, for somebody who sees a page and nothing else.
WHAT = {
    'browse': 'a small web shop with signed-in customers: of 100 requests 40 list products, 30 '
              'show one, 15 show earlier orders, 10 ask who is signed in, and 5 order something',
    'browse-login': 'the requests of `browse`, with a sign-in in every 1,000',
    'login': 'sign-ins to a small web shop, most of which is the hash of the password',
    'logout': 'sign-outs from a small web shop',
    'me': 'who is signed in, asked of a small web shop',
    'products': 'lists of 20 products of a small web shop',
    'product': 'single products of a small web shop',
    'buy': 'orders at a small web shop, of three products each',
    'orders': 'a customer\'s newest 20 orders at a small web shop',
    'order': 'single orders of a small web shop',
    'plaintext': OF_TECHEMPOWER + '"Hello, World!", without a database',
    'json': OF_TECHEMPOWER + 'a small object as JSON, without a database',
    'db': OF_TECHEMPOWER + 'one row of the database',
    'queries': OF_TECHEMPOWER + '20 rows of the database, each by a query of its own',
    'updates': OF_TECHEMPOWER + '20 rows of the database, each read and written back',
    'cached-queries': OF_TECHEMPOWER + "100 rows from a cache in the server's memory",
    'fortunes': OF_TECHEMPOWER + 'a web page made from a table of the database',
}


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
    def what(self):
        return WHAT[self.scenario]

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
    # Its P50 is how long a lone answer takes, which nothing else on the way can carry along.
    'one': Row('plaintext, one connection', 'plaintext', connections=1, cold=0),
    'connections': Row('browse, 2,000 connections', 'browse', connections=2000),
    'at-once': Row('browse, 32 at once on each', 'browse', connections=8, at_once=32),
    'many': Row('20,000 connections (Windows: 10,000)', 'browse', connections=20_000,
                ways=('http1', 'h2')),
}


def seconds_to_try(connections):
    """Of load, for a trial. On a full processor the first answer of each of thousands takes a slow
    server several seconds: a small busy machine had none by HTTP/3 in 1 s, and the last of 2,000
    after 3."""
    return 12 if connections >= 10_000 else 3 if connections >= 1000 else 1


def on_windows(row):
    """The same as it can be there: Windows has 16,384 ports for the connections from here, for all
    programs together."""
    return dataclasses.replace(row, connections=min(row.connections, 10_000))
