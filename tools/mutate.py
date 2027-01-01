#!/usr/bin/env python3
"""Mutation check: does a test fail when the behaviour it claims to test is broken?

    tools/mutate.py FILE --from OLD --to NEW TEST [FILTER] [-p PRESET]
    tools/mutate.py FILE --from OLD --to NEW --cmd 'COMMAND' [--timeout S]
    tools/mutate.py --spec MUTATIONS.json [--since REV] [--only N,A-B,new,branch] [--match RX]
    tools/mutate.py --since REV [--all-inputs] [--ignore-added]   what the changes since REV
                                               may affect, in every spec (or the --spec ones)
    tools/mutate.py --since REV --near-hunks N --only never-ran    the end of a batch: those
                                               near a changed line, or new without a pass
    tools/mutate.py ... --skip-proven          not what an earlier run proved at this code
    tools/mutate.py --unproven [--spec F]      the entries that no recorded run proves at
                                               this code, of every spec; runs nothing
    tools/mutate.py --rerun-failed [FILE]      what did not pass in the last run, or FILE's
    tools/mutate.py ... --show-output          also what the oracle of a survivor printed
    tools/mutate.py --spec A.json,B.json,...   several specs (or --spec A --spec B), a
                                               summary line per spec as it finishes and one
                                               for the run (each line `SPEC#N`; --only
                                               takes one spec, but for new and branch)
    tools/mutate.py ... --list | --estimate    what a run would run, and its cost; runs
                                               nothing (--dry-run is --estimate)
    tools/mutate.py ... --yes                  run it though it takes over 10 min
    tools/mutate.py ... --indices              each spec's selected indices on one line
    tools/mutate.py --spec F --list --at REV   the spec as committed at REV (no worktree)
    tools/mutate.py [--spec F] --test NAME     the entries whose oracle is that test
    tools/mutate.py ... [--no-compile] [--no-baseline] [--at REV] [--quiet]
    tools/mutate.py --check-spec [SPEC...] [--stats] [--with-patch PATCH]
                                               (or --spec F --check [--compile])
    tools/mutate.py --check-spec --changed [REV]       the specs a branch touched
    tools/mutate.py --touched [REV] [-j N] [--yes]     after a change of a type or a name:
                                               the entries whose line is gone or whose
                                               mutant no longer compiles; runs no oracle
    tools/mutate.py FILE --from OLD --to NEW TEST|--cmd C --append-to SPEC --why TEXT
    tools/mutate.py --spec PROPOSED.json --append-to SPEC   several, over one baseline
    tools/mutate.py --union SPEC [OTHER...]
    tools/mutate.py --rename-prefix OLD NEW [--spec F] [--write]   after a directory moved
    tools/mutate.py --restore [--at REV]
    tools/mutate.py --self-test    the verdict rules on sample outputs (ci.sh deps)

Each mutation replaces OLD (which must occur exactly once in FILE) by NEW, runs
`tools/check.py test TEST [FILTER]`, and puts FILE back byte for byte, whatever happens
(a failure, a timeout, Ctrl-C). A spec is a JSON list of
{"file", "from", "to", "test" or "cmd", "filter" (optional), "why" (optional),
"preset" (optional), "timeout" (optional, seconds, for "cmd"), "expect" (optional)}. An
entry's "preset" overrides -p for that entry: for a behaviour one compiler has and the
default preset's lacks (Clang's frame elision on linux-clang), or a test only a cross
preset registers. `"expect": "survives"` records a mutant no test can kill (an
unreachable defensive line; its "why" says why): its survival is reported `[survives]`
and counts as a pass, and its being killed fails the run (`[KILLED, expected to
survive]`: drop the field).

Before any mutant, each distinct oracle runs once on the unmodified tree (the baseline):
if one fails, its spec does not run (`[BASELINE FAILS]`, `mutate: refused`), since every
mutant would then count as killed; the other specs run, and the exit status is 1.
An oracle that skips there (a tool it needs is not on this machine) judges nothing: its
entries do not run, `[SKIPS HERE]` gives the test's reason, a line names the entries, the
summary counts them, and a run whose other entries all passed has the exit status 4.
`--no-baseline` skips it (a test run green a moment ago). Several specs run one after
another, each the baselines of the oracles no earlier spec ran, its entries, and a
`mutate: SPEC: N of M killed` line, so a run cut short keeps the verdicts of the specs it
finished; the last line, `mutate: N of M killed`, is the whole run's, and says how many
entries were not run and why (`; 14 not run, proven at this code; 3 left out`).
Before that, every run compiles each mutant's file, in all its specs (a `.py` file
compiled; a C or C++ file's translation unit, or for a header one that includes it and
every other unit of the entry's test that does, since a template body may be instantiated
in one test source only, from build/PRESET's compile database). One that does not build
(`[INVALID]`), or whose OLD is not found once, is named there, before any oracle has built or
run; the others run, and the exit status is 1. A mutant it cannot place is `unchecked` and
runs as usual, and so is one whose unit does not build unmutated either (a generated header
not yet made). The pass ends after 3 minutes, and says how many mutants it left unchecked.
`--no-compile` skips it. `--check --compile` does only the pass, and all of it.
It compiles as the build does, through the same ccache, so that the oracle's build, and every
later run at the same code, takes the object from there: a mutant is compiled once. Up to
`-j N` (4) compile at the same time, each shown to its own compiler at the file's own path
(tools/mutate/shown.py), where no include directory can hide it; the oracles run one after
another, on the mutant written into the file.

A run first prints what it will cost, as `--estimate` does, and a selection that takes over
10 minutes (measured times at their middle, guesses at their low end) is refused (exit 2)
without `--yes`; the refusal prints the command line of a part that fits, the one for what is
left after it, and the one that runs all with `--yes`. A run that is
still going after 10 minutes stops without it too (exit 3), before its next oracle and
never within one: it keeps the verdicts it has, says how many entries are left and prints
the command that goes on there (`--skip-proven`).

`--check-spec` validates specs without building: every entry has "file", "from", "to" and "test" or
"cmd"; its file exists; its `from` occurs exactly once there and differs from its `to`; its "expect"
is "survives" if present, and present when its "why" says it survives ("Survives:", "(survives:
...)", "SURVIVES on ...", "expected survivor", at the start or after punctuation); its "test" (each
of a comma list) is a ctest name its preset registers, and its "filter" is part of a TEST_CASE name
in that test's sources (both read from the CMake files by tools/cmake_tests.py; a preset it cannot
read is an `[UNREAD]` problem). One `[STALE]` line per problem, with the entry's "why", and below an
entry's last one its other fields whole, as the spec holds them (of the first 20 entries); exit 1 on
any. A `[WARNING]` line, which changes no exit status, names an entry whose `to` leaves a parameter
or a local of a C or C++ function unused (-Werror refuses the mutant: keep a use, `(void)name`), and
one of main whose `from` is now in another function than where the branch left main, while the old
one has a reworded line like it (a new function with the same line took the entry over). A `from`
found in no place of its file is looked for in the other files of its component (the nearest
directory above it with a CMakeLists.txt, else its own directory; build directories left out; text
of 8 characters or more), and the line names where it is now
(`; it is in F (moved: point "file" there)`: a split left the entry behind). With no SPEC it checks
every tracked `*mutations.json` outside `plan/` (review records there are snapshots of the code they
reviewed); `ci.sh deps` runs it. `--changed [REV]` (REV main by default) checks only the specs
changed since the merge base of REV and HEAD, or holding an entry whose file changed (uncommitted
and untracked files count), as `check.py lint` does for its files; and those with a test or filter
whose name is in a line that a changed file lost, or in the directory of a changed CMakeLists.txt. A
name that a CMake function or a macro elsewhere builds is `ci.sh deps`'s to find. `--stats` adds two
lines: the entries per oracle (`cmd`, or the test's preset), and how many tests and filters were
checked, and how many not (a preset it cannot read; a filter after a test problem, or on a test
whose sources hold no TEST_CASE name). A review's spec may hold entries whose filter names a case
only the review's patch adds: such an entry carries `"needs_patch": true` (the patch beside the
spec, `X.patch` for `X-mutations.json`) or a patch's path, and its filter may name a TEST_CASE that
the patch's added lines hold; `--with-patch PATCH` does that for every entry checked. While an
entry's patch does not exist yet (the review is still writing it), the entry is checked, and runs,
against the working tree, whose sources must hold the case; `--with-patch` naming a missing file is
a problem.

Selection, for --spec: `--since REV` runs the entries whose verdict may differ from the one they had
at REV: those not in the spec's copy at REV (all of them when the spec did not exist then), and old
ones for one of these changes since the merge base of REV and HEAD (uncommitted and untracked files
count): the "file" (any code in it), the build of its test, a case the oracle can run, other code of
its test files, another source of its test program or a file its command names. What
tools/mutate/reasons.py cannot place counts. An old entry is left out, and counted, when its test
files only gained cases (`new cases`: they can only kill more; an expected survivor does run), when
its filter leaves out every changed case (`other cases`), and when only files changed that its test
is built from but are neither its tests nor the "file" (`elsewhere`: `--all-inputs` runs these).
`--list` names every reason of each entry, with the changed file, and `--reason entry,function,case`
runs only those that one of these reasons selects: whose own text, code or killing case changed.
Comments, blank lines, READMEs, changelogs and specs are no change. Per spec, a line says how many
entries were selected and for which reason, and one how many were left out. A "cmd" oracle's inputs
are the files its words name (globs expanded), except that a
`tools/check.py test NAME[,NAME] [-p PRESET]` in it stands for those tests (not tools/check.py: 133
QEMU entries were selected once because it changed); a "test"'s are its executable's sources
(tools/cmake_tests.py) and the non-source files beside them, or for a test with no executable (a
script, a QEMU runner) every file of the directory whose CMake files add it, else the tests/
directory of the entry's component. `--ignore-added`: a file added since REV is no change.

For the end of a batch, when that is more than the time holds (a change of a CMake file that every
test is built with selected 14,214 entries), tools/mutate/selection.py keeps a part of it.
`--near-hunks N`: of the entries that the branch did not add, those within N lines of a changed line
of their file, and those whose filter names a case that changed. `--only never-ran`: those of the
branch that no run here saw pass, also without --since. Both together: what either takes. Each entry
left out is listed with the reason, but with --quiet, and the count comes last; a selection of
nothing has the exit status 1.
`--since REV` with no --spec selects so from every tracked spec (after a merge: `--since HEAD^1`),
and so does `--only new` or `--only branch`: every entry that this tree, or the branch, added.
`--only N[,N...]` the entries at those indices (0-based, as `[STALE] SPEC#N` and each line's `#N`
count: the first entry is #0, and a run, `--list` and a `[STALE]` report say so in a line); a word
may be a range `A-B` (both ends in), `new`: the entries not in HEAD's copy of the spec, or `branch`:
those not in its copy at the merge base of main and HEAD, committed or not (the two words several
specs take; when `new` selects nothing but the branch has committed entries, the "0 of N entries
selected" line says to use `branch`); `--match REGEX` those whose file, why, test, filter, cmd or
from REGEX finds; `--test NAME[,NAME...]` those whose oracle is one of these tests: a name of the
entry's "test" list, a test a `tools/check.py test` in its "cmd" runs, or a word of its "cmd" (a
unittest file; a glob word matches the files it names). They combine. `--test` with no --spec
selects from every tracked spec, naming only the specs it selects from. `--skip-proven` leaves out,
of what the others select, each entry that an earlier run in this tree killed (or saw survive as
expected) with the same entry, code, build, test, machine and environment (tools/mutate/proven.py
says what that covers and what not); the summary counts them, and no run skips an entry without the
option. A selection first checks the whole spec as `--check-spec` does: its problems are printed,
the selected entries still run, and the exit status is 1. `--append-to SPEC` writes what the run
kills at the end of SPEC, creating it if needed: a single mutation (with `--why`), or the entries of
`--spec PROPOSED.json`, a list of proposed ones, each with its own "why" (one whose "expect" is met
counts too). They are written when the run ends, also when it is stopped or out of time; what SPEC
already holds is not repeated, and what `--skip-proven` leaves out is written. A "test" entry gets
the "preset" -p gave, unless it names one or it is the default. `--union SPEC [OTHER...]` merges
specs into SPEC: a SPEC holding git conflict markers is split into its sides, and the entries of the
later side and of each OTHER that the first side lacks are appended to it. What one side deleted
since the two parted is left out, and named.
`--rename-prefix OLD NEW`, after a directory moved (an area rename), rewrites every entry's "file"
under OLD and every path word under OLD in its "cmd" to NEW, in every tracked spec (or the --spec
ones): a dry run printing `SPEC#N FIELD: OLD -> NEW` per change, and with `--write` the specs
written (each keeps its layout; only the changed values are replaced) and checked as `--check-spec`
does.

`--list` prints each selected entry (its label and oracle), and `--estimate` (or
`--dry-run`) only the counts: per spec, the entries by oracle kind (cmd; host: a linux-*
harness binary, a library test, a twin or a script run on one; image: another script test
or a cross or kvm preset, an image build and boot), the distinct oracles and the cost: a
range, from the times that runs here recorded in build/mutate/times.json, else from
similar oracles, else guessed (guesses can be several times too high), with how many entries
rest on which (tools/mutate/estimate.py). Neither runs or writes anything, so
neither waits for the lock: `--since main --estimate` before a long run. `--indices`
prints, per spec, only the selected indices on one line (`SPEC: 0-3,7`, `none`), in the
form `--only` takes.

`--unproven` runs and builds nothing: over every tracked spec, or --spec's, it names the
entries whose last recorded verdict was no pass, those without a run and those that passed at
other code (tools/mutate/standing.py), by the runs that this checkout and its worktrees
recorded on this machine. Its last line begins with how many last verdicts were no pass, the
count to act on; the total counts every entry that has not run since the record began, and
says how long ago that was. `--skip-proven` is stricter: it asks for a run in this checkout.

`--at REV` runs the mutations in a checkout of REV (a worktree kept in build/mutate-at/,
so its build is reused; `git worktree remove` it when done), to show that a survivor
predates a change. The spec is read from this checkout; its files resolve in REV's. With
`--list`, `--indices` or `--estimate` it instead shows the spec as committed at REV
(`git show`; no worktree is made): the indices another branch's entries had.

`--cmd` (a spec's "cmd") makes any shell command the oracle, run from the repository
root: a Python tool's unit tests, for example
`--cmd 'python3 -m unittest -q tools/tests/test_docs_check.py'`. Its exit status is the
verdict. A mutant of a `.py` file that does not compile, a unittest run of no test
("NO TESTS RAN", "Ran 0 tests"), a run whose every test was skipped, and a run past
its limit are [INVALID]. The limit is the entry's "timeout", else `--timeout S`, else 300
s; but a mutant of a `.py` or `.sh` file, whose command builds nothing (no check.py,
ci.sh, cmake, ctest, ninja, make or qemu_run.py word), runs at most 5 times its oracle's
baseline time, at least 20 s: a mutant that makes a test slow (unittest diffing a long
list) is then a hang in seconds, and its line says the limit came from the baseline.
Oracles run with PYTHONDONTWRITEBYTECODE set, and the cached bytecode of a mutated `.py`
file is deleted after the mutant is written and after the restore, so neither side runs
the other's `.pyc` (a same-size mutant written in the same second matches it).

One line per mutation:
  [killed]   the test failed against the broken code: it tests the behaviour
  [SURVIVED] the test passed against the broken code: it does not (fix the test). Below it
             stand the callers of the changed function, by its name: through which of them
             did no test come? (tools/mutate/callers.py)
  [INVALID]  OLD was not found once, or the mutant did not build (choose another mutation)
The exit status is 0 only if every mutation was killed (or, marked "expect": "survives",
survived): 1 for any other verdict or a problem, 2 for a usage error or a refusal, 3 out of
time, 4 when only entries whose oracle skips here did not pass, 130 stopped by a signal. A
failure that is not the test failing (no such test, a filter matching nothing, a skip, a
timeout, SIGKILL or SIGTERM from outside the test, as when memory runs out) is [INVALID], not
[killed]; these markers are not read inside a unittest run's failure reports, whose
messages may quote them (a test of this tool). `--quiet` (`-q`) leaves out the
`[killed]` lines, so a run prints only what needs a look, the summary, and once a minute how
far it is. Text that
starts with `-` is given as `--from=-x`.

A run writes each verdict, as soon as it is known, to a file in build/mutate/verdicts/ that
it names at its start: a JSON object a line, with the entry, the verdict and, for one that is
no pass, the end of the oracle's output (tools/mutate/verdicts.py has the format). So a run
that was killed, or whose output was cut, loses nothing. The last 10 stay. `--show-output`
prints the last 40 lines of that output under a `[SURVIVED]` or `[INVALID]` line (for a
"test", its log's). `--rerun-failed` runs the entries that did not pass in the last run, or
in the one that wrote FILE, on its preset and `--timeout` unless they are given. An entry is
found in its spec as it is now: also one whose text was repaired, by its file and its `why`,
or its index; one that is not there any more is named (`[GONE]`) and does not run. What such
a run could not judge is still a failure for the next `--rerun-failed`.

The original of a file being mutated is kept in build/mutate/ until it is restored;
`--restore` puts back any left by a killed process. A run that writes files (a mutant, a
restore) holds build/mutate/lock (a flock; the file holds its PID): a second run in the
same tree is refused, naming that PID, so it never restores a live run's mutant as a
leftover. The kernel drops a dead run's lock, and the next run takes it over. While it is
held, or an original is left, what builds refuses to start (`[REFUSED]`, exit 2; the run's
own oracles go on): `check.py build`, `test`, `gate` and `precheck` (so `footprint.py` and
`readme_image.py` too), the tiers and building stages of `ci.sh`, the fuzz campaign and the
coverage (tools/mutate/held.py); and so does tools/commit_checks.py, for `git add` takes what
the file holds at that moment. A run whose mutant was staged or committed all the same says so
at its end, names the file or the commit, and fails (tools/mutate/staged.py).
After its last oracle, also when it was stopped, a run compares each file it mutated with
what it was before the first mutant: one that still holds a mutant is restored; one that
holds something else was written by another program, stays, and fails the run. A
`[WARNING]` names a file that was changed while it held a mutant (that text is kept in
build/mutate/) and the other files of the repository that changed during the run
(documents and specs aside), since a verdict may then be of other code.
Nothing an oracle started outlives it: every process below it is ended when it ends, at
its time limit, and when the run is stopped (SIGINT, SIGTERM, SIGHUP: the file is restored
and the last line says how many entries have a verdict) or killed. A Docker container is
no process below it, and stays.
This replaces editing the source by hand, running the test and editing it back (review
2026-12-09: about 60 such rounds in one session, and one leftover diff).

The code is the package in tools/mutate/: `apply` (writing a mutant and restoring the file, the
lock), `since` (what changed and what an oracle reads), `reasons` (why a change selects an entry),
`units` and `includes` (a file's functions, a program's files), `oracle` (running the oracle, the
baseline and the verdicts), `contain` (running a command so that nothing it started outlives it),
`compile` (the compile pre-pass), `spec` (checking, selecting, appending and merging specs), `warn`
(what the check warns of), `times` and `estimate` (the recorded times, `--list` and `--estimate`),
`proven` (`--skip-proven`), `verdicts` (the file of a run's verdicts), `held` (whether anything may
be built), `staged` (whether git was given a mutant), `rename` (`--rename-prefix`) and `cli` (this
command line). `replay.py` there checks `--since`'s rules on the recorded changes of verdict. This
file is the entry point every document and spec names.
"""
import os
import sys

# Run as a script, tools/ is sys.path[0], and the package directory there is found before
# this file.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mutate import cli  # noqa: E402


if __name__ == '__main__':
    sys.exit(cli.main(__doc__))
