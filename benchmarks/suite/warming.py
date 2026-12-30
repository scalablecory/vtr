"""When a server of the suite has warmed up: one rule for all of them.

.NET compiles its code again while it runs. On one full processor that takes over a minute, with
half minutes between in which hardly anything changes (load/tests/warming_test.py has such a
course). The warm-up of the load tool compares a few seconds and ends in one of those. So the suite
puts full load on a server in pieces, and goes on until several in a row bring nothing: they are not
clearly faster than the fastest one before them. A server that only varies ends that sooner or
later, since its fastest piece stays the measure.
"""
import statistics

PIECE = 8  # seconds
QUIET = 3  # pieces that have to bring nothing
FASTER = 0.03  # this much more is something
MOST = 30  # pieces; then it is told that the server still became faster
RULE = [PIECE, QUIET, FASTER, MOST]
SHORTEST = PIECE * (QUIET + 1)


def steady(rates):
    """Whether the server has stopped getting faster, by the requests a second of all pieces."""
    before, last = rates[:-QUIET], rates[-QUIET:]
    return bool(before) and max(last) <= (1 + FASTER) * max(before)


def until_steady(piece, seconds=PIECE, most=MOST):
    """`piece()` puts the load on for `seconds` more, `most` times at most, and gives its requests a
    second and whether the load tool had to wait for a processor. How it went, for a file:
    {'seconds': of load, 'steady': whether it stopped getting faster, 'rate': of the last pieces
    together, 'disturbed': whether the tool waited in one of those, 'rates': of all}."""
    rates, waited = [], []
    while len(rates) < most and not steady(rates):
        rate, wait = piece()
        rates.append(rate)
        waited.append(wait)
    return {'seconds': seconds * len(rates), 'steady': steady(rates),
            'rate': statistics.mean(rates[-QUIET:]), 'disturbed': any(waited[-QUIET:]),
            'rates': rates}


def took(seconds):
    """How long a warm-up with so many seconds of load lasts, about: the load tool also starts and
    ends for each piece."""
    return seconds * (PIECE + 1.5) / PIECE
