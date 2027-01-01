"""suite_check.py --again: one cell again and again, each time by a server of its own before fresh
databases, up to the first try that does not go right. Its files and what all sides said stay."""
import collections
import contextlib
import math
import os
import shutil
import time

import share_cell
from suite_notes import Cannot, last_line

LINES = 15  # of each file of the try that did not go right
TELLS = 60  # seconds from one word to a person who waits to the next


def add_options(parser):
    parser.add_argument('--again', type=float, metavar='MINUTES',
                        help='the one cell that is asked for, by a new server each time, up to the '
                             'first try that does not go right')
    add_priority(parser)


def add_priority(parser):
    parser.add_argument('--normal-priority', action='store_true',
                        help='of Windows, for one server: a trial runs at a low one, which hides '
                             'how long an answer takes')


def look_at_priority(said, servers):
    """Raises Cannot for an option --normal-priority that would do nothing, or too much."""
    if said.normal_priority and (not said.windows or len(servers) != 1):
        raise Cannot('--normal-priority is for one server on Windows (--servers and --windows): '
                     'several at once would leave others no time')


def the_cell(minutes, servers, cells):
    """(server, row, way) of the only cell of `cells`, which are cells_of()'s of all `servers`.
    Raises Cannot, before anything starts, when it is not one or cannot be asked."""
    if not minutes > 0 or math.isinf(minutes):
        raise Cannot('--again takes the minutes, more than 0')
    if len(servers) != 1 or len(cells) != 1:
        raise Cannot('--again is for one cell, and these options ask %d: name one each by '
                     '--servers, --rows and --ways' % len(cells))
    row, way, _, why = cells[0]
    if why:
        raise Cannot('this cell cannot be asked: ' + why)
    return servers[0], row, way


def why_not(status, why, last):
    """Why a try did not go right; empty: it did. `status` is that of its process, `why` what the
    process noted of the cell (None: nothing), and `last` the last line that it said."""
    if why and not share_cell.word_of(why):
        return why
    if status:
        return 'the check broke off: ' + last
    return 'the check ended without a word of this cell' if why is None else ''


def until_wrong(one, minutes):
    """Calls one(), which says (why not, the word of the cell), until it has a reason or the time
    is over, once at least. Returns what the right ones were, the reason, and the seconds."""
    right, began = collections.Counter(), time.monotonic()
    told = began
    while True:
        why, word = one()
        at = time.monotonic()
        if not why:
            right[word] += 1
        if why or at - began >= 60 * minutes:
            return right, why, at - began
        if at - told >= TELLS:
            told = at
            print('%d tries so far, and each went right' % right.total(), flush=True)


def text_of(right, why, seconds):
    """What a person reads of it."""
    many = right.total()
    words = ', '.join('%d %s' % (count, word) for word, count in right.most_common())
    if why:
        return 'Try %d, after %.1f minutes, did not go right: %s%s' % (
            many + 1, seconds / 60, why, '\nThose before it: ' + words if many else '')
    # That share of bad tries which leaves 1 chance in 20 that all of these are good.
    return ('%d tries in %.1f minutes, and each went right (%s).\nA fault that comes in %d %% of '
            'the tries would be missed by so many 1 time in 20.' % (
                many, seconds / 60, words, math.ceil(100 * (1 - 0.05 ** (1 / many)))))


def new_folder(folder, cell):
    """One that no earlier run has: that may hold the files of a fault."""
    for number in range(1, 1000):
        out = os.path.join(folder, '-'.join(['again', *cell, str(number)]))
        with contextlib.suppress(FileExistsError):
            os.makedirs(out)
            return out
    raise Cannot('%s has 999 runs of this cell' % folder)


def said_in(folder):
    """The last lines of each text that a try left: of the server and its databases, the load tool
    and the check."""
    out = []
    for name in sorted(os.listdir(folder)):
        if name.endswith('.txt'):
            with open(os.path.join(folder, name), encoding='utf-8', errors='replace') as f:
                lines = f.read().splitlines()
            out += ['', '%s%s:' % (name, ', its last %d of %d lines' % (LINES, len(lines))
                                   if len(lines) > LINES else ''),
                    *('  ' + line for line in lines[-LINES:] or ['it is empty'])]
    return out


def run(folder, cell, minutes, attempt):
    """Whether all tries went right. attempt(folder) makes one there, with its text in the
    part-SERVER.txt of the folder, and says (its status, what it noted of the cell)."""
    mine = new_folder(folder, cell)

    def one():
        shutil.rmtree(mine)  # the last try's, which went right
        os.makedirs(mine)
        status, why = attempt(mine)
        last = last_line(os.path.join(mine, 'part-%s.txt' % cell[0]))
        return why_not(status, why, last), share_cell.word_of(why or '')
    right, why, seconds = until_wrong(one, minutes)
    lines = [text_of(right, why, seconds), *(said_in(mine) if why else ())]
    print('%s: %s\n\nThe files of the last try are in %s.' % (
        ', '.join(cell), '\n'.join(lines), mine))
    return not why
