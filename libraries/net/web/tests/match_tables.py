#!/usr/bin/env python3
"""Route tables drawn at random, as C++, for web_match_tables_test.

    match_tables.py SEED COUNT OUT.hpp

Writes COUNT tables of a few routes each and a macro `VTR_TABLES(X)` that names them all.
Two of three tables have no route of texts alone: one such route anywhere makes the matcher
walk every path with a '%' a second time, which hides what the first walk does. The texts are
few, short and also numbers and booleans, and most routes are another one with a segment
changed, so that the patterns of a table overlap: routes drawn one by one seldom do.
Some routes have a predicate that no request of the test meets, each with a status of its
own. A pair of routes that the table refuses to compile (decision 0101) is not drawn; were
that wrong here, the test would not compile. The numbers are this script's own (a linear
congruential generator), so a seed gives the same tables with every Python.
"""
import sys

TEXTS = ('a', 'ab', '5', '-3', 'true', 'abcdefghij')
KINDS = {'digits': 'std::uint32_t', 'signed': 'std::int32_t', 'boolean': 'bool',
         'text': 'std::string_view', 'rest': 'std::string_view'}
METHODS = ('GET', 'GET', 'PUT', 'HEAD', 'POST')
ROUTES = 5


class Draw:
    """The random numbers."""

    def __init__(self, seed):
        self.state = seed

    def below(self, limit):
        self.state = (self.state * 6364136223846793005 + 1442695040888963407) % 2**64
        return (self.state >> 33) % limit

    def one_of(self, things):
        return things[self.below(len(things))]


def takes(kind, text):
    """Whether a capture of `kind` takes the segment `text`."""
    if kind == 'digits':
        return text.isdigit()
    if kind == 'signed':
        return text.removeprefix('-').isdigit()
    return kind != 'boolean' or text in ('true', 'false')


def refused(a, b):
    """Whether a table with the routes a and b, each a method and its segments (a text, or a
    1-tuple of a capture's kind), does not compile."""
    if a[0] != b[0]:
        return False
    first = second = crossed = False
    for x, y in zip(a[1], b[1]):
        if ('rest',) in (x, y):
            first |= x != ('rest',)
            second |= y != ('rest',)
            return crossed or first == second
        if x == y:
            continue
        if isinstance(x, str) and isinstance(y, str):
            return False
        if isinstance(x, str):
            if not takes(y[0], x):
                return False
            first = True
        elif isinstance(y, str):
            if not takes(x[0], y):
                return False
            second = True
        elif 'text' in (x[0], y[0]) or {x[0], y[0]} == {'digits', 'signed'}:
            crossed = True
        else:
            return False
    return len(a[1]) == len(b[1]) and (crossed or first == second)


def draw_route(draw):
    """A method and up to four segments."""
    segments = []
    count = draw.one_of((0, 1, 2, 2, 2, 3, 3, 4))
    for i in range(count):
        if draw.below(100) < 55:
            segments.append(draw.one_of(TEXTS))
        elif i + 1 == count and draw.below(100) < 40:
            segments.append(('rest',))
        else:
            segments.append((draw.one_of(('digits', 'signed', 'boolean', 'text', 'text')),))
    return draw.one_of(METHODS), segments


def variation(draw, route):
    """`route` with one segment of another kind, or with a catch-all in place of its end."""
    segments = list(route[1])
    at = draw.below(len(segments))
    kind = draw.one_of(('text', 'text', 'digits', 'boolean', 'rest', 'rest', 'a text'))
    if kind == 'rest':
        segments[at:] = [('rest',)]
    elif segments[at] != ('rest',):
        segments[at] = draw.one_of(TEXTS) if kind == 'a text' else (kind,)
    return draw.one_of(METHODS), segments


def draw_table(draw, all_capture):
    routes = []
    while len(routes) < ROUTES:
        route = draw_route(draw)
        if routes and draw.below(100) < 65:
            other = draw.one_of(routes)
            route = variation(draw, other) if other[1] else route
        if all_capture and all(isinstance(s, str) for s in route[1]):
            continue
        if not any(refused(route, other) for other in routes):
            routes.append(route)
    return routes


def written(route, status):
    """The C++ of a route; with a status, one whose predicate no request meets."""
    method, segments = route
    path = ''.join('/' + (s if isinstance(s, str) else '{c%d%s}' %
                          (i, '...' if s == ('rest',) else ''))
                   for i, s in enumerate(segments)) or '/'
    types = ', '.join(KINDS[s[0]] for s in segments if not isinstance(s, str))
    predicate = ', web::header<"x-never", "1", %d>' % status if status else ''
    return 'web::route<"%s", "%s", any<%s>%s>' % (method, path, types, predicate)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    draw, count = Draw(int(sys.argv[1])), int(sys.argv[2])
    out = ['// Written by match_tables.py %d %d.' % (int(sys.argv[1]), count), '#pragma once',
           '#include <vtr/web/testing/match_cases.hpp>', 'namespace vtr::web::testing {']
    for t in range(count):
        routes = draw_table(draw, t % 3 != 0)
        lines = [written(r, 460 + i if draw.below(4) == 0 else 0)
                 for i, r in enumerate(routes)]
        out.append('struct drawn_%d : web::routes<\n    %s> {};' % (t, ',\n    '.join(lines)))
    out += ['}', '#define VTR_TABLES(X) ' + ' '.join('X(drawn_%d)' % t for t in range(count)), '']
    with open(sys.argv[3], 'w', encoding='utf-8') as f:
        f.write('\n'.join(out))


if __name__ == '__main__':
    main()
