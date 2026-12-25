#!/usr/bin/env python3
"""Tries every way in which broken saves in a row can go wrong in flash, for `kept`'s rule.

usage: kept_search.py [--cuts N] [--starts N] [--places N] [--place FILE]

The numbers of the rule (marks, ranks, places for marks) are read from detail/place.hpp, so
that a change of one is tried by the test that runs this. What is searched is a model, not the
C++: two areas, each a copy and the places for its marks, one cell each. A program or an erase
that the power cuts leaves its cell weak: at every start it shows ones, noise, or anything
that was written to it since the last erase that ended. Within one start it shows one of them.

A start sees the areas and saves once or twice, and the power goes at any step. After at most
`--cuts` broken saves in a row, a start must see the last value whose save returned, or a later one.
A save that returns starts the count again.

It ends when `--starts` starts lose nothing, or when no start finds a state that is new: then
no number of starts does. Exit status 1: a value was lost, and the way there is printed.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

PLACE = Path(__file__).resolve().parents[1] / "include/vtr/kept/detail/place.hpp"

# A copy is (rank, value); a mark is (copy, rank); a cell is EMPTY, ("sure", what), ("weak",
# frozenset of what) or USED, a mark that says nothing. Views show ONES or NOISE for a cell
# that is no copy: NOISE also for one whose read fails, which place.hpp treats as a broken mark.
EMPTY, USED = ("empty",), ("used",)
ONES, NOISE = "ones", "noise"
LATER = 1000  # a value after every one that a state has


def constants(path: Path) -> dict[str, int]:
    text = path.read_text(encoding="utf-8")
    found = {}
    for name in ("saved_above", "confirmed_above", "confirming_marks", "least_marks"):
        match = re.search(rf"constexpr [\w:]+ {name} = (\d+);", text)
        if match is None:
            sys.exit(f"kept_search: {path} has no constant `{name}`")
        found[name] = int(match.group(1))
    return found


def held(cell):
    """What the cell may show, but for ones and noise."""
    if cell in (EMPTY, USED):
        return frozenset()
    return cell[1] if cell[0] == "weak" else frozenset([cell[1]])


def weak(what):
    return ("weak", frozenset(what))


def views(area):
    """Each (copy, highest rank of a mark for it, last place in use) that a start may see."""
    first = area[0]
    if first == EMPTY:
        copies = [ONES]
    elif first[0] == "sure":
        copies = [first[1]]
    else:
        copies = [ONES, NOISE, *first[1]]
    seen = set()
    for copy in copies:
        partial = {(0, 0)}
        for place, cell in enumerate(area[1:], 1):
            after = set()
            for rank, last in partial:
                if cell[0] in ("empty", "weak"):
                    after.add((rank, last))
                if cell[0] in ("used", "weak"):
                    after.add((rank, place))
                for of, its_rank in held(cell):
                    after.add((max(rank, its_rank) if of == copy else rank, place))
            partial = after
        seen |= {(copy, rank, last) for rank, last in partial}
    return seen


def in_force(seen):
    first, second = seen[0][1], seen[1][1]
    if not first and not second:
        return None
    return 1 if second > first else 0


class Cut(Exception):
    pass


class Start:
    """One start: the cells, what it sees of them, and the step at which the power goes."""

    def __init__(self, areas, seen, cut_at):
        self.areas = [list(area) for area in areas]
        self.seen = [list(view) for view in seen]
        self.left = cut_at

    def step(self):
        self.left -= 1
        return self.left == 0

    def erase(self, area):
        if self.step():
            self.areas[area] = [weak(held(cell)) for cell in self.areas[area]]
            raise Cut
        self.areas[area] = [EMPTY] * len(self.areas[area])
        self.seen[area] = [ONES, 0, 0]

    def program(self, area, place, what):
        cell = self.areas[area][place]
        cut = self.step()
        sure = cell == EMPTY and not cut
        self.areas[area][place] = ("sure", what) if sure else weak(held(cell) | {what})
        if cut:
            raise Cut
        view = self.seen[area]
        if place == 0:
            view[0] = what
        else:
            view[1:] = [max(view[1], what[1]), place]

    def confirm(self, rule):
        """False when the area has no place left for the marks."""
        now = in_force(self.seen)
        if self.seen[now][2] + rule["confirming_marks"] >= len(self.areas[now]):
            return False
        for _ in range(rule["confirming_marks"]):
            copy, rank, last = self.seen[now]
            self.program(now, last + 1, (copy, rank + rule["confirmed_above"]))
        return True

    def write(self, rule, value):
        now = in_force(self.seen)
        rank = self.seen[now][1] + rule["saved_above"]
        copy = (rank, value)
        self.erase(1 - now)
        self.program(1 - now, 0, copy)
        self.program(1 - now, 1, (copy, rank))


def told_apart(area):
    """The area without what no start can tell: marks of copies that it cannot show or that
    a sure mark outranks, and the order of the places before the last sure one."""
    best = {copy: 0 for copy in held(area[0])}
    for cell in area[1:]:
        if cell[0] == "sure" and cell[1][0] in best:
            best[cell[1][0]] = max(best[cell[1][0]], cell[1][1])
    cells, last_sure = [], 0
    for place, cell in enumerate(area[1:]):
        if cell[0] in ("sure", "used"):
            last_sure = place
            if cell[0] == "used" or best.get(cell[1][0], -1) != cell[1][1]:
                cell = USED
        elif cell[0] == "weak":
            cell = weak(m for m in cell[1] if m[1] > best.get(m[0], sys.maxsize))
        cells.append(cell)
    cells[:last_sure] = sorted((USED if cell == weak(()) else cell for cell in cells[:last_sure]),
                               key=repr)
    return (area[0], *cells)


def shifted(areas, safe):
    """The same state with the lowest rank 1; values: 1 is `safe`, 0 is older, others later."""
    areas = [told_apart(area) for area in areas]
    copies, ranks = set(), []
    for area in areas:
        copies |= held(area[0]) | {mark[0] for cell in area[1:] for mark in held(cell)}
        ranks += [mark[1] for cell in area[1:] for mark in held(cell)]
    below = min([*ranks, *(rank for rank, _ in copies)]) - 1
    name, taken = {}, {}
    for rank, value in sorted(copies):
        number = 0 if value < safe else 1
        if value > safe:  # two numbers only for two copies of one rank
            number = taken[rank] = taken.get(rank, 1) + 1
        name[(rank, value)] = (rank - below, number)

    def moved(place, cell):
        if cell in (EMPTY, USED):
            return cell
        what = [name[w] if place == 0 else (name[w[0]], w[1] - below) for w in held(cell)]
        return ("sure", what[0]) if cell[0] == "sure" else weak(what)

    return tuple(tuple(moved(place, cell) for place, cell in enumerate(area)) for area in areas)


def renumbered(area, same):
    """The area with the value LATER for the copy `same`."""
    def copy(what):
        return (what[0], LATER) if what == same else what

    def moved(place, cell):
        if cell in (EMPTY, USED):
            return cell
        what = [copy(w) if place == 0 else (copy(w[0]), w[1]) for w in held(cell)]
        return ("sure", what[0]) if cell[0] == "sure" else weak(what)

    return [moved(place, cell) for place, cell in enumerate(area)]


def outcomes(state, seen, rule):
    """Each (what happened, areas, safe value, broken) that one start with this view leads to."""
    start = Start(state, seen, 0)
    if rule["skip_same"] and start.confirm(rule):
        # Every other value is older than this one now, whenever somebody tried to save it.
        same = start.seen[in_force(start.seen)][0]
        yield "saved the same", [renumbered(area, same) for area in start.areas], LATER, False
    for cut_at in range(1, 100):
        start = Start(state, seen, cut_at)
        safe = 1
        try:
            start.confirm(rule)
            for value in (LATER, LATER + 1):
                start.write(rule, value)
                safe = value
                yield "saved", start.areas, safe, False
            break
        except Cut:
            yield f"cut at step {cut_at}", start.areas, safe, True


def search(rule, places, cuts, starts):
    """The way to a lost value, or None; and how far it went."""
    def area(copy):
        return (("sure", copy), ("sure", (copy, copy[0])), *[EMPTY] * (places - 1))

    first = shifted((area((1 + rule["saved_above"], 1)), area((1, 0))), 1)
    reached = {first: (0, None, "")}  # broken saves in a row, the state before, what happened
    todo = [first]
    for start in range(starts + 1):
        found = {}
        for state in todo:
            broken, tried = reached[state][0], set()  # many views lead to the same cells
            for seen in ((a, b) for a in views(state[0]) for b in views(state[1])):
                now = in_force(seen)
                if now is None or seen[now][0][1] == 0:
                    way = [f"then a start sees {seen}"]
                    while state is not None:
                        _, before, what = reached[state]
                        way.append(f"{what or 'at first'}: {state}")
                        state = before
                    return way[::-1], f"start {start + 1}"
                if start == starts:
                    continue
                for what, areas, safe, cut in outcomes(state, seen, rule):
                    count = broken + 1 if cut and safe == 1 else int(cut)
                    key = (tuple(map(tuple, areas)), safe, cut)
                    if count > cuts or key in tried:
                        continue
                    tried.add(key)
                    after = shifted(areas, safe)
                    if after not in reached or reached[after][0] > count:
                        reached[after] = (count, state, f"{what}, having seen {seen}")
                        found[after] = None
        if not found and start < starts:
            return None, f"{len(reached)} states, and no start finds another one"
        todo = list(found)
    return None, f"{len(reached)} states in {starts} starts, stopped there"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cuts", type=int, default=3)
    parser.add_argument("--starts", type=int, default=4)
    parser.add_argument("--places", type=int, help="for marks; default: least_marks")
    parser.add_argument("--place", type=Path, default=PLACE, help="detail/place.hpp")
    parser.add_argument("--skip-same", action="store_true",
                        help="only confirm for a first save of the value that is there: this "
                             "loses, so the rule writes it anew")
    args = parser.parse_args()
    rule = constants(args.place) | {"skip_same": args.skip_same}
    places = args.places or rule["least_marks"]
    way, how_far = search(rule, places, args.cuts, args.starts)
    what = f"{args.cuts} broken saves in a row, {places} places for marks"
    if way is None:
        print(f"[ok] {what}: nothing lost ({how_far})")
        return 0
    print(f"[FAIL] {what}: a value is lost at {how_far}")
    for line in way:
        print("  " + line)
    return 1


if __name__ == "__main__":
    sys.exit(main())
