# Self-review: tools H83, H84, B91 and B94

- **Date:** 2026-12-31. **Branch:** `hv-lanes`, final commit `027b918bb`.
- **Merge:** `94a43dee0` (round t340). The lead had no conflicts and made no fixes.

## Process

All four items were read before the first was written. That was right for B91, where the
first design was wrong: a refusal under `--built-elsewhere` would have ended a run of the
suite in its second hour, when somebody edited a source meanwhile. Who passes a flag today
was the question to ask first.

**B94 did not reproduce.** A script that merged two changed copies of the real page showed
in a minute that `measure` already wrote over the markers. The item came from a
self-review that said "by hand, three times", and nobody had tried the tool. What the
trial did find was a conflict elsewhere in the page, which the tool called "rewritten". A
request for a tool should say what the tool did when it was tried.

## Inefficiency

**The second `done` chose 47 tests that had passed at the same commit 3 minutes before.**
It is not that `done` does not add up its parts (B89): it does, by each test's result and
the fingerprint of its inputs. The fingerprints of my first run were wrong. A result is
stored without one, and `History.resolve()` fills it in later for every open row of the
store, which all worktrees share, by the input lists of the tree that happens to call it.
Another worktree ran `done` in between. Its tree gives 40 of the 51 fingerprints that
stand at my results, and it does not know `count_runs_test`, whose row has an empty one.
So none was mine, and the tests were due again. This may be what B89 saw too; I did not
look at that run. It can also go the other way, a test that is taken as passed by
another tree's list of inputs; I have not seen that. Filed as B-new.

`load_machine_share_test` failed once and then passed, unchanged by this batch. It cost
the first `done` its verdict (H80 and the item in phase 12r have it).

## Rework

- The relay went into the checkout's `build/databases-machine` at first. A dangling link
  there, the very case of H84, would have ended the run in `mkdir`. It has a folder of its
  own now. The test's case for the link did not reach that line: it stands in `place.py`'s
  test, and the relay is built in `in_hyperv.py`.
- A test set a source's time a minute ahead, built, and wondered that it was still old.

## The work product

`suite.py` and `conformance.py` stay over the size limit. `count_runs.py` has not made a
new run on Hyper-V since it moved; the next one there should be made with it.

## Recommendations

- **script:** `resolve()` fills in the rows of its own worktree alone, or the recorder
  stores the fingerprint at once (B-new).
- **rule:** a request about a tool's fault names the command that was tried and what it
  printed.
