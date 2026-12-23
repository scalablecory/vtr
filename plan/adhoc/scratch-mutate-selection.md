# Scratch: what a mutation run selects, and what it costs (tools.md A1 to A5)

A proposal. Nothing of A1 or A4 is built until the lead answers. The counts come from a
prototype that applies the rules below to past commits; it is not in the tree.

## What history shows

I looked for entries that existed before a branch and whose `"expect"` changed in it: the
recorded cases of a verdict that changed. There are 20, in 14 branches. (e2ad0f152 has 8
more, not counted: their `why` said "survives" already and only the field was added.) A
verdict that changed and was not recorded is not in this evidence.

- **Today's `--since` selects 19 of the 20, one of them by luck.** Two changed, as far as I
  can tell, because of code that `--since` never looks at: files the test links, outside
  the mutated file.
  - `http` `server_accept.hpp` (336b78568): not selected. uring's listeners began to wake
    on `descriptor_freed`, so http's own wake had no oracle left.
  - `netstack` `stack_tables.cpp` (7bcd9f459): selected only because the README or spec
    beside its tests changed. In code, only `tcp` and other netstack sources changed (or
    the entry never had an oracle; I cannot tell which).
- **The proposed `--since` selects 18 of the 20: it loses the lucky one.** `--all-inputs`
  below is meant to select both of these; I have not run a prototype of it.
- **A1's narrow rule (the quoted line or its function) selects 11 of the 20.** The other
  seven of the 18 changed because of the program under test (`hello.cpp`, a twin's host
  file) or another function of the mutated file.
- **Much of what `--since` selects is no input at all.** It counts every file beside the
  tests, so a change to `tests/README.md` or to the spec itself selects the whole spec. So
  does an executable bit (this branch: 762 entries, about 2.3 h by the estimate).

## A1. What each selection takes

Every old entry gets the reasons that apply to it:

| Reason | Meaning | `--since` | `--by-line` |
|---|---|---|---|
| `entry` | added, or any field changed | yes | yes |
| `function` | its quoted text or the function around it changed | yes | yes |
| `file scope` | code outside functions changed in its file (a macro, type, constant, include) | yes | yes |
| `unknown` | the change cannot be placed: a scan that fails, a renamed file, a CMake file, preset or script the oracle uses | yes | yes |
| `case` | a `TEST_CASE` it can run changed or went (its `filter` counts) | yes | yes |
| `helper` | other code of its test files changed | yes | yes |
| `new cases` | its test files only gained code, and it is an expected survivor | yes | yes |
| `other function` | another function of the mutated file changed | yes | left out |
| `program` | another source of its test program changed | yes | left out |
| `new cases` | the same, and it is not an expected survivor: a new case can only kill more | left out | left out |
| `elsewhere` | a file of another component that the test is built from changed | left out | left out |
| no input | a README, a mutation spec, a comment, an executable bit | not counted | not counted |

- `--since REV` keeps its name and meaning (the entries whose verdict may differ) and
  loses the `no input` row and the second `new cases` row. `elsewhere` is not selected
  today either; now it is reported. It selected 18 of the 20.
- `--by-line` is a new option of `--since`, for use while developing. It selected 11 of
  the 20, so it is not what a batch closes with, and its output says so.
- `--all-inputs` is a new option of `--since` that also takes `elsewhere`. It reads the
  build's own dependency lists; a test that is not built is `unknown`. Before it is
  called done it must select the two entries above.
- Every selection prints what it left out, per reason, and the option that takes it:

      mutate: mutations.json: 14 of 95 entries selected since main (5 entry, 4 file scope, ...)
      mutate: left out: 13 new cases, 3 elsewhere (--all-inputs runs them)

- The last line of a run repeats the number: `mutate: 14 of 14 killed; 16 left out`. It
  never says "all".
- A new `#define`, `#if`, specialization or `using namespace` in a test file counts as
  `helper`, not as new code beside the old.

Counts of old entries selected, before and after (entries the branch added run as well):

| Branch (its last commit) | Today | `--since` | `--by-line` | Verdicts that changed: today, `--since`, `--by-line` |
|---|---|---|---|---|
| 12g mDNS addresses (87b4984f9), `log`'s spec | 85 | 9 | 1 | none |
| the same, every spec | 499 | 423 | 185 | none |
| http2 pulling handler (a54c16445) | 159 | 20 | 20 | 1, 1, 1 |
| netstack stale handle (525d60457) | 159 | 4 | 4 | 1, 1, 1 |
| http throw past the head (2b7026b64) | 129 | 40 | 10 | 1, 1, 0 |
| 12g NTP `/now` (482a606e8) | 316 | 197 | 128 | 4, 4, 2 |
| hello-web IPv4-only hooks (60d32f85a) | 337 | 327 | 0 | 1, 1, 0 |

The first row is A1's own example: with the 5 added entries, 14 run, the number its worker
picked by hand. hello-web stays large, because its program is an input of nearly every
entry and history shows that this matters. A2 and A4 are what helps there.

## A2. The cost before it is paid

Before anything is compiled, a run of a spec prints the entries, the estimate (A5) and what
most of it comes from. When the low end of the estimate is over 10 minutes it stops, exit
2, unless `--yes` is given. `--estimate` and `--list` are unaffected.

Callers that would need `--yes`: none run by a script (`ci.sh`, the workflows and
`check.py` start no mutation run); commands in documents are for people.

## A3. Everything compiled first

The compile pass already runs before the oracles, but spec by spec. It moves in front of
the first baseline for all specs together, and the run stops if a mutant does not build,
unless `--keep-going` is given.

## A4. `--skip-proven`

A verdict is recorded in `build/mutate/proven.json` with a hash of the content of:

- the entry: file, `from`, `to`, oracle, filter, preset, timeout and `"expect"`;
- for a test program: every source, header and library source it is built from (ninja's
  list, read after the baseline built it), the build commands of its target, the
  compiler's `--version`, the CMake files and `CMakePresets.json`, the test's command and
  properties, and the tracked files of its component's `tests/` and of the paths in its
  command;
- for a script test: that of each target it declares, the directory that adds it, and all
  Python under `tools/`;
- for a `cmd` oracle: every tracked file but mutation specs, since nothing says what a
  command reads;
- `mutate.py`, `check.py`, the QEMU version and `uname -r`.

An entry is skipped only when all of it is equal; anything unreadable means it runs. Only
`killed` and expected `survives` are recorded. The summary says
`mutate: 3 of 3 killed; 14 not run, proven at this code`.

`tools/ci/run.py`'s ledgers do not fit. They compare modification times, which each mutant
changes, and the built binary, which each mutant rebuilds. What does fit, and is reused, is
their list of what a script test depends on.

Not covered: the C library, a tool found on `PATH`, and an oracle that passes or fails by
chance (one kill counts as proof, as it does today).

`--only new` stays as it is; `--only new --skip-proven` is the "already run in this tree"
that A4 asks for.

## A5. Estimates from measured times

Each run records the seconds of every baseline, compile and mutant per oracle and preset.
`--estimate` uses them, says how many entries it has times for, and gives a range. Without
a time it uses the median of the same kind of oracle, then the guess of today. This is
being built now, since nothing here depends on it.

## Questions for the lead

1. Is `--by-line` wanted, given that it selected 11 of 20? The alternative is `--since` alone.
2. Is 10 minutes the right limit for `--yes`? It is your own limit for asking.
