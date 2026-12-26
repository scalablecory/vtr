# Self-review: the APIs of json, time, coro, sync and core (12m)

- Date: 2026-12-26. Plan item: `json`, `time`, `core`, `sync` and `coro` in
  `plan/phase-12m-apis-from-examples.md`.
- Branch `worktree-agent-a8aa1182a5f5ea088`, merged as `b8c5364dd`. Seven of eight items
  landed. Item 5 (`start_owned`) was built, reviewed and left out; it is kept on the local
  branch `coro-start-owned`.
- The lead's notes: a conflict in `PLAN.md` alone, regenerated; the claim narrowed; a note
  to the Linux lead on what changed for callers. windows-clang, linux-clang, linux-asan,
  hello-web on kvm-x86_64, outer (877 s) and the image's size passed after the merge.

## Process

- I began with the hardest item, and its design decided nothing for the other seven. The
  seven small ones first would have been ready to merge while the design was thought over.
- The guides were written last, in one go for four libraries. For `sync` that found
  nothing new. For `web-json` it was nearly forgotten: its guide had no word on names
  until I looked for the changelog's "Usage guide unchanged" line and saw that its users
  want to know.
- windows-clang came after the merge of main. The brief of a worker says "at its first
  build" for a component that it builds, and I had it as a closing check.

## start_owned: what would have shown it earlier

The wish was one line of an example: a page that its owner gives up. What I built was
giving up any `vtr::task` whose waits are all callbacks, found out at run time: 1,076
added lines in 16 files, 538 of them tests. A fresh reader made ten findings, with
programs that crash it. These signs were there before the code:

1. **I had to read every awaiter of the tree to know whether it was safe.** An operation
   whose safety needs a list of all code that could stand behind it makes a promise over
   an open set. Then either a type closes the set, or the promise cannot be given. When I
   asked for that audit, the design was already answered. The audit was useful for its own
   findings.
2. **The question was put at the wrong time.** "Can this task be given up now?" was
   answered by a walk over frames and a count of waits. "Which tasks can be given up at
   all?" is answered by the compiler, for a coroutine type whose `await_transform` takes a
   callback and its own kind by value. I went from "a documented sentence" to "a check at
   run time", and never wrote down the third row, "does not compile", with its limit. The
   lead's message had even named `await_transform`; I took the other half of that
   sentence, the panic.
3. **It touched what did not ask for it.** `async_frame.hpp`, `callback.hpp`, the
   executor's `callback.hpp`, a line of decision 0119, and the mutation entries of
   `throw-trace` and `dns`. An addition for one user that needs the insides of three
   headers is no addition.
4. **Its rules grew by exceptions.** Callbacks alone; not while it runs; not through a
   scope; a join counts as one less for each. Each was right by itself. Each was also a
   place where the reader found a hole.
5. **My 538 lines of tests asked whether it does what I meant.** The reader asked who else
   can reach it: an owner with static lifetime, a task held by reference, a destructor
   that answers a sibling, an over-aligned result. Those four fit on a page and need no
   code of the feature; each is a question to the design. Most of the ten findings follow
   from them.

So the check is a half page before the first line: the user's program in ten lines; the
bad state; who can create it, as a list; for each, refused by the compiler, at run time,
or by a sentence; and what in the tree must change that did not ask. When the middle
column is "run time" for a use after free, the design goes to a reader, not the code.

What was right: to stop at a commit with a decision record and ask, instead of going on to
the guide, the mutations and the gate. That kept them all from being spent on it.

## Inefficiency

- One gate run (9 minutes) failed on a json test that I had not run, because I ran only
  the tests that I had touched. The whole set of json takes 4 s of tests once built. The
  rule is in the worker's file ("run every changed component's full test list on both
  compilers after each commit that changes what a component accepts or sends").
- A windows-clang run failed at once for the ring tests, which that preset does not have.
  The tool said so clearly; I had not asked `list --tests` first.
- The summary of the conversation was made twice in the middle of documents. What saved
  the state was `build/brief.md`; lists of "still to do" by file were worth more there
  than the history.

## Rework

- `json_number_test` took `too_long` for the last code of the enum. Cause: a test that
  names the last enumerator goes wrong with each new one. It says `unnamed_value` now,
  which is the same trap for the next author.
- A test's struct was named `log`, which is a function in Windows' global namespace.
- Two new error texts cost hello_web 48 bytes, for programs without an enumeration. Found
  by the footprint diff right after the first build, and mended by a second `describe`
  without them. This is the rule working as written.
- The guide said that a room takes "about 1,600 bytes"; measured, it was 1,160. I had
  written it from a calculation.
- The mutant of `lost_between` survived random texts, since they are seldom near the
  limit. A case with limits that fit exactly kills it.

## The work product

- `json::names` and `list_errors` learn an enum's codes in two ways: one is told all of
  them, the other reads `__PRETTY_FUNCTION__` for 256 values. `json::names` could use the
  second to refuse a forgotten value when it is compiled, as `list_errors` does. Now the
  writer finds it when the program runs. Worth doing when json is next opened.
- `sync`'s `send(T&)` and `send(T&&)` changed what an old call means without a compile
  error. No caller was hurt, as there was none; with users outside it would need a louder
  change.
- `json::room` counts for the worst text of its length, so it is larger than most texts
  need. Its guide says so.

## Scripts and tools

- `check.py test --component-set json -p linux-gcc,linux-clang` exists in part; what I
  wanted is one call for "all tests of the components that this branch changed, without
  footprints, on both compilers", to run before each commit. It would have saved the
  failed gate.
- `ci/cost.py estimate` takes presets, and the worker's file says to price a gate with it.
  I gave it component names; it printed "not configured" six times and a total of 0 s, and
  that is no error. It should refuse a name that is no preset.
- `check.py test` for a list with one name that the preset lacks still builds the rest,
  but the exit status is 1 whether a test failed or none was there.

## Instructions

- "For risky code (storage, crypto, memory, lifetimes ...) ask the lead for a fresh reader
  when the first tests are green": for a new lifetime rule that is too late by the size of
  the code. The reader should get the half page above, before the code.
- "price every gate first with `tools/ci/cost.py estimate`" does not say how to price the
  gate of a component; the tool prices presets.

## Recommendations

- **agent:** before code for an operation that ends or destroys what somebody else may
  still use, write the half page (the program, the bad state, who can create it, what
  refuses it, what else must change) and send it to the lead for a reader.
- **rule** (`code.md`): when a safety claim needs a list of all callers or awaiters, close
  the set with a type, or do not claim it.
- **rule** (`tests.md`): a test of "every code" takes its codes from the enum
  (`detail/enumerators.hpp` can count them), not from the name of the last one.
- **prompt:** in a batch with one design item and several small ones, the small ones
  first.
- **script:** `cost.py estimate` refuses an unknown preset, and says how to price a gate.
- **script:** `check.py test --changed`: the changed components' tests on both compilers.
- **code:** `json::names` refuses a forgotten value when it is compiled.
