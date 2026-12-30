"""A server whose connections to PostgreSQL all have their statements prepared, for the cases of
conformance.py and techempower.py that count round trips: the first use of a statement on a
connection may cost one more. PostgreSQL's own log says who has sent what, so no number of rounds is
believed, which a server that gives its connections out in another way would need more of.
"""
import concurrent.futures
import time

import asking

THREADS = 24  # more than a server under test has connections (conformance.Shop.settings)
HELD = 0.05  # seconds: so long each call has its connection, and the others need the rest
PATIENCE = 60  # seconds

# The session of a line of the log (%c), by PostgreSQL's documentation of log_line_prefix.
OPEN = ("select to_hex(trunc(extract(epoch from backend_start))::bigint) || '.' || to_hex(pid)"
        " as session from pg_stat_activity where usename = 'shop'")


class NotWarm(AssertionError):
    pass


def sent(log):
    """The prepared statements that each session has used, by a log. Those without a name are left
    out: a client that prepares after some uses sends the first ones so, and its own questions."""
    by_session = {}
    for session, how, sql in asking.statements(log):
        its = by_session.setdefault(session, set())
        if how.startswith('execute ') and how != 'execute <unnamed>':
            its.add(sql)
    return by_session


def lacking(by_session, opened):
    """Those of the open sessions that have sent nothing, or not all that others of their kind have.
    A server may have some for orders and others for what it reads, so of one kind are those that
    have a statement in common. A session of ours, by psql, is in the log too and is none of
    them."""
    kinds = []  # what each kind has sent
    for session in opened:
        its = set(by_session.get(session, ()))
        for kind in [kind for kind in kinds if kind & its]:
            kinds.remove(kind)
            its |= kind
        kinds.append(its)
    return {session for session in opened
            if not by_session.get(session) or by_session[session] not in kinds}


def warm(shop, calls):
    """Gives the open sessions, once each has sent all that its kind sends, and the last calls made
    none send its first. `calls` are functions of a number that is another one each time; together
    they send all that is counted later."""
    log, begun, number, end = '', shop.data.log_size(), 0, time.monotonic() + PATIENCE
    before = None
    with concurrent.futures.ThreadPoolExecutor(THREADS) as many:
        while True:
            with shop.relay.holding(HELD):
                work = [many.submit(call, number + i) for i, call in enumerate(calls * THREADS)]
                for each in work:
                    each.result()
            number += len(work)
            log += shop.data.log_from(begun + len(log.encode()))
            opened = {row['session'] for row in shop.rows(OPEN)}
            by_session = {each: its for each, its in sent(log).items() if each in opened}
            left = lacking(by_session, opened)
            if opened and not left and by_session == before:
                return opened
            before = by_session
            if time.monotonic() > end:
                raise NotWarm('after %d calls %d of the server\'s %d connections to PostgreSQL lack'
                              ' statements that others have sent' % (
                                  number, len(left), len(opened)))


def tell_strangers(log, opened):
    """Prints how many sessions of the log are none of `opened`: connections made since. That is no
    fault, unless a call waited for one, which then took too many round trips."""
    if new := set(sent(log)) - opened:
        print('    while they were counted it used %d new connections' % len(new))
