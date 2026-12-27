# Self-review: web-client's kept connections and bodies in pieces

- **Date:** 2026-12-27. **Plan item:** phase 12m, `web-client` (kept https connections,
  what a request sends in pieces, a server that answers early).
- **Branch:** `worktree-agent-a7cf2b0545b4bba1f`, reported at d5f7c3da5.
- **The lead's notes:** merged without a conflict; the lead read `kept.hpp`, the rule for
  using a connection again and `quiet_timer.hpp`, and found nothing to change. The round
  after the merge was still running when this was written, and `origin/main` did not show
  the merge yet.

## Where to look first if something breaks

Of the two gaps that the report names, the overloads that nobody read, and not the 51
entries: those stand on code that the last changes did not touch, while the overloads are
new. But they are not my first place either. That is `send_and_listen` in
`libraries/net/web-client/include/vtr/web/detail/exchange.hpp`: it replays a request into
nothing so that `http::client` reads an answer that came early, which rests on how `http`
behaves inside, and `http` changed in the last merge. The tests passed after that merge;
the mutants did not run again.

## Process

- **The size of an image was measured last, and it was a design question.** The code for
  bodies in pieces was in every program with a client. The first diff, after the readers
  and the mutants, showed it: the fridge had grown by 29.4 KB of code, and overloads of
  their own took that to 19.8. The rule asks for this diff at the first build. I had run
  the readers, 30 new entries and four presets on a shape that I then changed.
- **That diff was itself late by a wrong name.** `hello_web_uefi` does not exist. The job
  ended with exit code 0 and "unknown target" in its text.
- **The three small programs were worth their time.** Writing them as a user would found
  `options.extra = {{...}}`, which read memory that was gone, without a warning.
- **The reader's second look was worth it too:** five findings in the repairs of the
  first eleven.

## Inefficiency

- **`check.py warm` ran over an hour** at one job for each of 8 presets, on a machine with
  load 6 of 32, and the lead had to tell me. Three builds side by side with two jobs each,
  of named tests, were done in minutes. Four of the 8 presets are not in the gate.
- **The gate ran four times**, for 2.5, 14.5, 9 and 14 minutes. Each time it was right.
- **The disk filled** and took the machine down. My folder had 11 GB again at the end.

## Rework

| what | cause |
|---|---|
| Overloads for a body in pieces | the footprint diff came last, as above |
| `line` renamed to `server_line` | two libraries share `vtr::web::detail`, and I did not look whether the name was free there |
| The memory test, twice | I moved its wait into a coroutine to please clang-tidy. GCC allocates that frame, and the test refuses memory at that moment |
| `fridge_home_footprint` | its pattern counted a function of the program, as the type of an argument has `service_browser` in its name |
| `web_client_cost_runs` | an earlier batch hid a changing digit behind "...", with a comment that said so. The digit before it changed one day |

Two of these passed my own look first:

- **The repair of the memory test was committed without its test on GCC.** I gave
  `check.py test` three `-p`, and it took the last alone. The output had one line for
  linux-asan and none for the others, and I did not see that they were missing.
- **The third gate's "consumer" failure was in the second gate too.** I had printed the
  first 60 lines of what was not `[ok]`, and it came after them.

**A correction to my report:** it says that `check.py list --users` has a gap. It lists
compositions by design, and `check.py test --dependents web-client` names what I missed.
I did not know of it. What is missing is a line that says so, and that is what is filed.

## The work product

- `exchange.hpp` is over 700 lines, and has the way to the server, the sending, the
  listening and the redirects in one class. The sending and listening would be a file of
  their own. Not now: both workarounds go when `http` can do these things, and the class
  gets smaller by itself.
- Two libraries in one `detail` namespace will clash again. `web::detail` is shared by
  `web`, `web-client` and `web-server`. The consumer step finds two definitions in one
  program, but not two inline functions of one name and signature, which the linker joins
  in silence. I compared the names by a pattern once, by hand, and found no other.
- A `body` that hides its source's type costs one table of functions. It was right to keep
  it, and only the way in had to be split.

## Scripts and tools

- **`tools/probe.py --cxx clang`** panicked with `network-testing`, and I went round it with
  `--like`. The cause took four minutes once I looked: the libraries have
  `VTR_ASYNC_FRAMES` and the probe has not. Filed.
- **How often does each line come?** I wrote a script of ten lines: run a program 40 times
  on two busy cores, sort, count. It showed in one run which lines changed and between
  which values, where `--repeat --load` says how often the test failed. An option of
  `--repeat` that counts the different outputs, by line, would do it.
- **`check.py test -p A -p B`** takes B and says nothing. It should take both or refuse.
- **`footprint.py diff`** ended with 0 when it had built nothing.

## Instructions

- "What can still change a header comes before the mutation run" is there, and so is the
  diff at the first build. I kept neither for the pieces. The list "The order at the end"
  begins with the footprint diff, and reads as if that were its place.
- The rule for memory tests says to run them on linux-asan. A test that refuses memory
  depends on which frames a compiler joins, so it needs GCC as well.
- `check.py warm` is asked for before the gate without a word on its one job a preset.

## Recommendations

- **script:** `check.py test`, `build` and `gate` refuse a second `-p`, or take both.
- **script:** `footprint.py diff` ends with an error when a target is unknown.
- **script:** `--repeat N` counts the different outputs by line.
- **script:** `check.py warm` takes a number of jobs, and leaves out what the gate named
  does not build.
- **script:** a check that no two components define one name in one `detail` namespace.
- **rule (`tests.md`):** in a test that refuses memory, what waits is a loop and not a
  coroutine, and it runs on linux-gcc after every edit.
- **rule (`tests.md`):** no "..." in an expected output over a number that changes; find
  what changes it, and let the peer order its writes.
- **agent:** the footprint diff of a program that does not use the feature, and of one
  that uses the library without it, comes with the feature's first build; the closing
  list repeats it.
- **agent:** a failed gate's list is read to its end, not to a number of lines.
