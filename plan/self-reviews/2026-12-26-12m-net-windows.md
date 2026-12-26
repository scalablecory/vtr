# Self-review: the finished network on Windows

- **Date:** 2026-12-26. **Plan item:** phase 12m, "Shared: a finished layer over the
  protocols", slice 2; decision 0261.
- **Branch:** `worktree-agent-a132a4c840ae4f87b`, reported at 7279651b1, merged as
  e1e9b8dac.
- **The lead's notes:** no conflicts and no fixes. The check round after the merge was
  still running when this was written.

## The reader's points, and what would have found them

I have fifteen on record: ten of the first look (19429f54e), and A to D with the panic's
text of the second (24e49c265). "The list" is the table of ten questions in slice 1's
self-review, which I had from the start. This is a judgement made afterwards, with the
answers known.

| Point | On the list? | What finds it |
| --- | --- | --- |
| 1. A burst to a busy server of this computer is refused | no | What else does this answer mean? "Refused" is also "full" |
| 2. `launch` throws after it spawned | no | For each call of the user's code: what is already running when it throws? |
| 3. `needs_network` lets `web::answer` out | no | The check run over each public type of the libraries above |
| 4. A mutant that drops arrived bytes lives | no | The orders of read, bytes and stop as a table, a case for each |
| 5. `~port` panics with nothing stuck | yes | Is a number the bound of the whole, or of one step? |
| 6. The guard misses programs and a bind | no | A list of the ways a port is opened, and of the programs |
| 7. A detached coroutine wakes after the executor is gone | no | For each member destroyed: who can still be woken by it, and what do they need? |
| 8. The concept's sentence is false for an earlier stop | partly | The same table of orders as 4 |
| 9. Any failure of an IPv6 socket is "no IPv6" | yes | What if each input from the machine is wrong? |
| 10. Three texts, and a freed port in a test | partly | Who reads each text, and is it so? |
| A. Three programs lost the guard | no | See below |
| B. `~port` goes on for ever | yes | For each loop: what ends it if the other side never does? |
| C. `~ring` too, on Linux | yes | The same |
| D. Templates over a number pass `needs_network` | no | As 3 |
| The panic hides what was thrown | yes | Who reads it, and can they do what it says? |

So five plainly, two in part, eight not. The list is about a peer that sends bytes. What
it has no question for is the end of things (2, 7), and a check that claims to cover all
of something (3, 6, A, D).

**What would have caught A.** The first version asked for the word `net-system` in DEPS
and held these three programs; my better version, by closure, lost them. I proved the
guard in programs that had it and never compared the list of programs before and after.
That is one look at `build.ninja`. `tests.md` has the rule ("A rule with 'no', 'every' or
'all' gets the list of its things before its tests"), and I did not see that a CMake
function is under it. The function also answered "no" for a component that was not yet
defined, where it could not know: an error there would have shown it at the first
configure.

**What would have caught B.** Before the fix the five seconds were a bound of the whole
loop. The fix for point 5 starts them anew at each delivery, and with that nothing bounded
the loop. I tested what the change was for and did not ask what the old limit had also
held. One question at the diff of a limit finds it: what did this end before that nothing
ends now? No mutant can, since no case started an operation there.

## Process

- The order of the start was right: slice 1's tests without the system's names first, then
  the promise about arrived bytes, then the network. `trains` and `fetch` needed no change
  of their sources.
- I would write the end of a network as a table before its code: who waits (a task, a
  detached coroutine), on what (a closed stream, an open one, a time), and what ends it,
  for both systems. Points 2, 5, 7, B and C are cells of that one table, and they came in
  three rounds.
- `gate --only release,lint` belongs after the first commit, as the worker file says. I
  ran it at the end, and it found five faults, four of them mine and some as old as the
  first commits.

## Inefficiency

- The first run over fourteen components failed on names and texts, the second over four
  took 3 min 12 s. A third, of `x509-windows`, took 2 min 22 s, because I had left that
  component out of the list although its documents had changed.
- A mutant that hung held the tree for over four minutes, until the test's own limit. My
  bound in the test (a thousand turns) could not work: the coroutine never got a second
  turn. A thread that ends the child after ten seconds did, as another test of mine
  already had it.

## Rework

- `single_try` was built, measured, and deleted: an answer to "can a refusal be faster?"
  that was tried on an idle server only.
- The guard was written three times: by a literal name, by closure while things are
  defined, by closure at the end.
- The entry for `windows_programs_guarded` was killed by `mutate.py` and then refused by
  `--check-spec`, whose reader of CMake files does not know `CMAKE_GENERATOR`. It left the
  test out without a word.

## The work product

- `left_running` in `net/run.hpp` is close to the executor's function of that name. With
  one more parameter there, the copy could go; the file is the Linux lead's.
- The end of a network is in three places: `let_go`, `~port`, and the look in Linux's
  `~system_network`. If `~ring` refused an open descriptor by itself, as `~port` does,
  both systems would have one shape, and a program on a bare ring would gain it too. That
  is a question to the Linux lead, not urgent.
- `needs_network` with a marker in each class depends on people who add it. It is the
  limit of what a type can tell, and its comment says what passes.

## Scripts and tools

- **`tools/build_diff.py PRESET --base REV PATTERN`:** which programs link or compile
  something in one tree and not in the other. It would have shown A in a line.
- **`cmake_tests.py`** could say which conditions it took as false for a variable that it
  does not know, beside an entry whose test it does not find.
- **`check.py gate --changed`** lists the components of a branch; I typed mine by hand and
  forgot one.
- `footprint.py diff TARGET` without `--symbols` is a usage error that looks like a
  finished job when only the end of its output is read.

## Instructions

- "Run the ten questions" gave me a list to go through, and I took what it does not ask
  for as looked at. A list says what it is about: bytes from a peer.
- The worker file asks for a fresh reader once. The second look at the fixes found two
  regressions, so for code about lifetimes it is worth its cost.

## Recommendations

- **rule** (protocols, the questions; or code): three for the end of things. For each call
  of the user's code, what runs already when it throws? For each member destroyed, who can
  still be woken, and what do they need? For each loop in a destructor, what ends it if a
  resumed coroutine starts anew?
- **rule** (tests): a change to who gets a check compares the list of its things before
  and after, on the finished build.
- **rule** (code): a diff that moves or restarts a limit says what the old one also ended.
- **rule** (cmake): a function that is asked about a component not yet defined fails; it
  does not answer no.
- **agent:** the fixes of a reader's findings about lifetimes get a second look.
- **script:** the programs that differ between two builds, as above.
- **code:** ask the Linux lead whether `~ring` should refuse an open descriptor itself.
