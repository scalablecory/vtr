"""What a cell of suite_check.py says of a server at shares of its processors, in one of four words:

  ok       each share was measured, by runs that were long enough for how far it moves by itself
  1 of 3   one of the three was reached, and the load tool saw that the server is full with it: its
           processors, or one of its threads. A result about the server, and nothing is to be done.
           Or it saw that the way to a machine is full (suite_page.WAY_FULL): a result about this
           computer, which the page says. Or, of a machine of several processors alone, that nobody
           was full (suite_page.NOBODY_FULL): an open question, which the page says too. Or that the
           load tool was the limit (suite_page.TOOL_LIMIT), of a machine whose check was told how
           many threads the tool has: one of them was full (THREAD_FULL). Else a busy tool is a
           fault.
  open     its share moves so far from one second to the next that the runs say nothing, whether
           they hit or missed. So asking again until one hits makes no "ok" of it.
  a fault  the reason alone: the share missed by more than its movement explains, or anything else
           was wrong. A share that was not reached for another reason than these is one.

A cell is kept as a text: empty for ok, and the others begin with their word.
"""
import math
import re

import suite_page

compare = suite_page.compare
OPEN = 'open'
WORD = re.compile(r'(open|\d+ of \d+): ')
# How many shares of the programs may be open in one check. It is a reckoning and no measurement: a
# made-up server whose share moves by 4.5 points misses by chance in up to 4 of 100 runs at 50 and
# 75 % (load_share_test.cpp; at 25 % in up to 12). 4 in 100 are 1.8 of the 45 shares of three
# servers by five ways, and more than 5 come in 1 check of 100. By these words 2 and 3 of 45 were
# open in the two whole tables for Linux of 2026-12-30. What the number hides: up to 5 shares of a
# server that is broken and jumps, which in a check of one server is a third of all. So the page
# always says how many are open and how far each server's share moved.
MOST_OPEN = 5
TOOL_WAITED = 'the tool stood in line'  # Windows does not say it of any program
TOOL_BUSY = 'the tool was busy'  # too_little() of load/shares.cpp
# From this part of the time on, a thread of the load tool is the limit (the PC lead, 2026-12-31).
# The tool calls itself busy from less on.
THREAD_FULL = 0.9
MOVES = (
    'HOW FAR A SHARE MOVES by itself from one second to the next, in points of 100 (a standard',
    'deviation), where one was looked for again. Much more by one server than by the others is a',
    'finding about that server.')


def may_move(wanted):
    """As share_may_move() of load/steady_rate.hpp, from 0 to 1: change both."""
    return min(max(0.1 * wanted, 0.01), 0.05)


def seconds_for(moves, wanted):
    """How long a run would have to be, as seconds_for() there, without an upper limit."""
    roots = 3 * moves / may_move(wanted)
    return math.ceil(roots * roots)


def most_moved(loads):
    """How far a share of these moved from one second to the next (a standard deviation, from 0 to
    1), the largest: at a low share the looks can all have seen the same state. 0: nobody knows."""
    return max((load.get('share_moves') or 0 for load in loads), default=0)


def explained(moves, seconds):
    """How far a run can be off by that: twice the standard deviation of its mean, and the rate is
    no more exact, since it was found by looks that lasted as long."""
    return 2 * math.sqrt(2) * moves / math.sqrt(seconds)


def missed_by_chance(load, moves):
    """Whether a load that missed its share did so by no more than such a movement explains. When
    something was in the way of the load tool, that is the reason and not the server's movement."""
    asked, doubts = load['asked'], load['doubts']
    if not moves or suite_page.NOT_HELD in doubts or TOOL_WAITED in doubts or (
            compare.STOOD in doubts):
        return False
    wanted = asked['server_cpu'] / 100
    return abs(load['runs'][0]['server_share'] - wanted) <= (
        may_move(wanted) + explained(moves, asked['seconds']))


def is_open(load, moves):
    """Whether this load, whose numbers are all there, says nothing of its share. One that hit at
    once, before the server was looked at for long, has no movement of its own and stands."""
    if not load['runs'] or 'server_cpu' not in load['asked']:
        return False
    if suite_page.OFF_ITS_SHARE in load['doubts']:
        return missed_by_chance(load, moves)
    wanted, own = load['asked']['server_cpu'] / 100, load.get('share_moves') or 0
    return seconds_for(own, wanted) > load['asked']['seconds']


def open_shares(loads):
    moves = most_moved(loads)
    return [load for load in loads if is_open(load, moves)]


def points(moves):
    return '%.1f' % (100 * moves)


def open_text(loads):
    """'open: 75 % was asked for and 82.4 % measured. ...'; empty: none is."""
    those, moves = open_shares(loads), most_moved(loads)
    if not those:
        return ''
    ran = max(load['asked']['seconds'] for load in those)
    needed = max(seconds_for(moves, load['asked']['server_cpu'] / 100) for load in those)
    return '%s: %s. The share moves by up to %s points from one second to the next, and by that ' \
           'alone a run of %d s can hit or miss%s' % (
               OPEN, ', '.join('%d %% was asked for and %s measured' % (
                   load['asked']['server_cpu'],
                   compare.share_text(load['runs'][0]['server_share'])) for load in those),
               points(moves), ran,
               '. To tell, it would take {:,} s'.format(needed) if needed > ran else '')


def name_the_tool(loads, threads, processors):
    """Makes a result of each share of a server with `processors` that was not reached since a
    thread of the load tool was full: with so many threads, how busy they were and the rate that
    they got to. One whose threads had time left stays a fault."""
    for load in loads:
        its = load.get('tool_was_busy')
        if not its or its['busiest_thread'] < THREAD_FULL:
            continue
        load['missing'] = '%s%s with %d thread%s, busy for %.0f %% of the time%s, at %s requests ' \
                          'a second; the server was at %s of %d processor%s at most' % (
                              suite_page.NOT_REACHED, suite_page.TOOL_LIMIT, threads,
                              '' if threads == 1 else 's', 100 * its['threads'],
                              '' if threads == 1 else
                              ', and one of them for %.0f %%' % (100 * its['busiest_thread']),
                              '{:,}'.format(int(its['rate'])),
                              compare.share_text(its['server_share']), processors,
                              '' if processors == 1 else 's')


def limits_text(loads):
    """'1 of 3: not reached: 50 and 75 %, at most 33.2 % of 4 processors, ...': the shares that the
    server did not get to, for a reason that is a result; empty: it can use all."""
    shares = {}
    for load in loads:
        if load['missing'].startswith(suite_page.NOT_REACHED):
            shares.setdefault(load['missing'][len(suite_page.NOT_REACHED):], []).append(
                str(load['asked']['server_cpu']))
    if not shares:
        return ''
    return '%d of %d: %s' % (
        len(loads) - sum(map(len, shares.values())), len(loads),
        suite_page.NOT_REACHED + '; '.join('%s %%, %s' % (' and '.join(those), most)
                                           for most, those in shares.items()))


def text_of(loads):
    """Of a cell without a fault: what is open, else what the server cannot use; empty: ok."""
    return open_text(loads) or limits_text(loads)


def word_of(why):
    """'ok', 'open' or '1 of 3'; empty: it is a fault."""
    found = WORD.match(why)
    return found[1] if found else '' if why else 'ok'


def tried(load):
    """'82.4 (20 s)', or why there is no number."""
    if not load['runs']:
        return 'none (%s)' % (load['missing'] or 'no run ended')
    used = load['runs'][0].get('server_share')
    return '%s (%d s)' % ('?' if used is None else points(used), load['asked']['seconds'])


def tries_text(first, again):
    """'75 %: 88.1 (1 s), 82.4 (20 s), moves by 9.5': each share that was looked for again, with
    all that was measured for it."""
    before = {load['asked']['server_cpu']: load for load in first}
    out = []
    for load in again:
        share, moves = load['asked']['server_cpu'], load.get('share_moves')
        out.append('%d %%: %s%s' % (
            share, ', '.join(tried(each) for each in (before.get(share), load) if each),
            '' if moves is None else ', moves by ' + points(moves)))
    return '; '.join(out)


def moved(loads):
    """What the page adds up of a cell whose shares were looked for again."""
    by, at = max(((load.get('share_moves') or 0, load['asked']['server_cpu']) for load in loads),
                 default=(0, 0))
    return {'open': len(open_shares(loads)), 'by': by, 'at': at}


def movement_lines(cells, titles, programs):
    """How far each server's share moved, and how many are open: always said. `cells` is
    {server: [(which, number of its shares, moved() or None)]}, of those that were tried;
    `programs` are the servers whose open shares count. And how many of these are open."""
    out = list(MOVES)
    for name, its in cells.items():
        notes = [(note['by'], note['at'], which) for which, _, note in its if note]
        by, at, which = max(notes, default=(0, 0, ''))
        out.append('%s: %s; %d of its %d shares open' % (
            titles[name],
            'up to %s at %d %% (%s)' % (points(by), at, which) if by else
            'nobody knows how far' if notes else 'none was looked for again',
            sum(note['open'] for _, _, note in its if note), sum(many for _, many, _ in its)))
    counted = [(many, note) for name in programs for _, many, note in cells.get(name, ())]
    many = sum(note['open'] for _, note in counted if note)
    if counted:
        out += ['Of the programs, %d of %d shares are open. With more than %d this check is no '
                'pass:' % (many, sum(shares for shares, _ in counted), MOST_OPEN),
                'the computer is too uneven for it then, or a server is.']
    return out, many
