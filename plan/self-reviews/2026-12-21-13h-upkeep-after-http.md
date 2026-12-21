# E3 upkeep after the HTTP source bindings: author self-review

## Header

Date: 2026-12-21. Task: the standing upkeep pass, phase 13h's E3, with two mechanical
fixes named in the brief ([owning plan](../upkeep.md), the pass at 7082d60a). Branch:
worktree-agent-aa07b02725ad62c23, work 68fabe7f, merged as 3d2f2ff8. Lead notes: no
conflicts; the lead added the end time and checked independently that the split lost no
code line.

## Process

The scans took 158 s of a 20-minute pass; the rest was the two fixes. Saving the four
baseline binaries from this same tree before the first edit was right: paths matched, so
Clang's output could be compared byte for byte. I would write the comparison before the
edit too, and try it on two known binaries, because its first two versions were wrong
(Rework).

## Inefficiency

- The scan script was written by a shell redirect to `$S/scans.sh`, which the shell-edit
  hook refuses, and I launched the script in the same batch: it ran with no file (exit
  127). The worker brief states that rule; I missed it. A launch must not share a batch
  with the write it needs.
- The split moved 361 lines that had to be written out twice, once into `handler.hpp`
  and once as the text an Edit removes. `split_header.py` moves function bodies to
  `detail/`; nothing moves whole types to another public header.
- `gate http` took 461 s: the ASan build 139 s, Clang 89 s, and `ci.sh deps` 105 s, the
  second full deps run of the pass.

## Rework

- The GCC comparison first reported differing bodies in all four programs (143
  functions in `http_awaited_test`). All were faults of my script: it mismatched
  rip-relative operands, counted alignment padding, then read switch tables as literals.
  Fixed, it reports none. "Same symbol sizes" alone would have passed without showing
  why `.text` and `.rodata` differed.
- `move_entries.py`'s usage line runs it directly, but it is not executable; the first
  run failed and was repeated through `python3`.

## The work product

`handler.hpp` is a real seam: `http2` and `web` use those types without the connection.
They still include `server.hpp`; including the narrower header is a later choice, not
measured here. `read_all.hpp` removes the loop, but six twin files still have their own
connect, request and reply parsing around it, which is the larger duplication.

I left `memory_test.cpp`'s loop alone because a helper's coroutine frame could enter its
allocation counts. That was reasoned from the code, not measured, and the audit's
wording ("would join") is firmer than that.

## What the scans cannot see

- The copied read loop had one bug in nine places (0cda8366), and no earlier pass
  reported a copy. Every count was unchanged by it. The passes wrote "clone scans were
  not approximated", as the skill asks, so nobody looked.
- The planned clone scan would miss it too: B12, E1 and the skill all say
  "cross-component", and these copies are in one application's `sim/` directory.
- The best evidence was in Git: one commit making the same edit in many files. It takes
  one `git log` to find and needs no scanner.
- For this review I read the other lease-reusing read loops in `libraries/net/web/tests`
  and `libraries/net/dns/tests`. `web_fetch_test.cpp` and `dns_test.cpp` keep the lease
  uncleared on purpose, parsing the accumulated bytes. A text search for a missing
  `clear()` would therefore give false alarms.

## Scripts and tools

The binary comparison (allocated sections, sized symbols, frames, then each function
with addresses resolved) is already requested in `plan/tools.md` under the counted-parts
and `--disasm` items. This pass adds two needs: decode switch tables, and ignore the
order functions are emitted in.

## Instructions

- The skill's budget line, "the outer tier's twenty minutes of checking", does not say
  whether a fix's gate counts. One library gate is over a third of it.
- "Worktrees and branches: count" does not say whether `main` and the audit's own branch
  count as merged. I counted `main`; the previous pass does not say, so 10 and 16 may not
  be the same measure.
- The brief asked for a new item on `run.py --help` "checking first that it is not there
  already". It was there. The check is worth keeping in briefs.
- `.claude/rules/headers.md`, "Splitting a header", covers only bodies going to
  `detail/`. A header full of types needs another public header, with its own README
  line, CHANGELOG entry and export comment.

## Recommendations

Each was searched for in `plan/tools.md`, `plan/upkeep.md`, phase 13h and the skill, and
is not filed there.

1. Skill (`upkeep`, step 1): list the commits since the previous pass that make the same
   edit in three or more files, and treat each as a copy to extract.
2. Plan (13h's B12 and E1) and the skill's table: the clone scan also covers copies
   inside one component or application, tests and `sim/` included.
3. Script: `split_header.py` moves named types to another public header, then runs
   `move_entries.py`.
4. Rule (`headers.md`, "Splitting a header"): add the split into a second public header.
5. Skill (`upkeep`): say whether a fix's gate is inside the twenty minutes, and whether
   `main` and the audit's branch count as merged.
6. Script: make `move_entries.py` executable, or have its usage line name `python3`.
7. Code: give the hello-web twins one GET client over `read_all.hpp`, replacing the
   connect, request and reply parsing each file still has.
