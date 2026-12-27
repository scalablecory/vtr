# Self-review: files, log, chance and network on a desktop system (12m)

2026-12-26. Phase 12m, the items `ioring`, `log-windows` and `log-linux`, `random-windows`
and `random-linux`, `iphelper`, and `dns-windows` beside them. Branch
`worktree-agent-accfa5e6508f5999f`, last commit `f220f1b32`, merged as `f0327c2a0`. The
merge had no conflict but `PLAN.md`. The lead sent one change back before it: the
constructor of `dns-windows` must not fail for a watch that it can do without.

## What the second reader found that the tests did not

The reader took 3.5 minutes and had the code, not my conclusions. By then the four items
were committed, with 42 mutation entries killed for the new code of ioring, iphelper and
the logs. It found these:

| Found | Why no test had it | What would have found it earlier |
| --- | --- | --- |
| SIGPIPE ends the program when the reader goes in the middle of a long write | The test lost its reader before the write, never during it | A table of "when does the reader go" (before, during, between two writes) against each kind of output |
| A second SIGPIPE beside one that waits for the whole process | The test used `raise`, which is for the thread, and those merge | Reading signal(7) for the two kinds of pending signals before writing "none is added" |
| The logger waits on another user's pipe, though it "never waits" | The README named the fallback as a hazard, and I took a named hazard for a handled one | Asking of each fallback: does the promise in the class comment still hold there? |
| A log for a standard output that is not there goes to standard error | A null handle meant "none" to one function and "the default" to the next | A case with each standard stream missing |
| `create` removes its file by name, `grow` "never cuts" | Every test had one program at a time | For each call that looks and then acts: what if another program acts between? |
| `name_settings_watch` drops an error, and one watch is not enough for the servers | I wrote the `(void)` myself, with a comment for one cause of several | Listing what `read_name_settings` reads, and which watch tells of each |

They have one thing in common. The tests and the mutants were both made from my own list
of what can happen, so a mutant showed that a line was tested, and never that a case was
missing. The wrong sentences were all promises with "never", "none" or "nothing". The rule
is in `.claude/rules/tests.md` ("A rule with "no", "every" or "all" gets the list of its
things before its tests"), and I did not make the lists.

The lead's change is the same kind: I gave `dns-windows` a new way to fail for something
that only makes it faster, and wrote it in the report as a fact and not as a defect.

## Process

- The reader came after four commits, the merge of main and the mutation runs. The brief
  for workers says when: when the first tests are green, for code that decides about
  lifetimes. For `log-linux` that was before 15:51, and the reader began after 16:13. Its
  three repairs rewrote four mutation entries and one public comment.
- `dns-windows` was not in the brief. It was small, it was the watch's first user, and it
  should have been a question or a finding, since it brought its own failure to design.

## Inefficiency

- The whole gate for eight components ran three times (9.5, 9 and 6 minutes). The second
  failed for a stale entry in the website's spec, which was main's and already mended
  there. A fetch directly before the merge, and `mutate.py --check-spec` after it, take
  seconds and would have saved those 9 minutes.
- `check.py build` takes no `-j`, and `| tail` hid that the web app had not been built. It
  was seen only because I read the log.
- I removed the preset builds after my report, and `log_linux_bench` then missed the quiet
  window.

## Rework

- The case of the other user's pipe survived its mutant twice. I explained it before I
  looked: a pipe of one page is full with one byte in it. Commit `2778202b2` says that
  its entries were run, and does not say that one had survived; `941be42fb` does.
- Two entries of the new watch survived at first (the order of asking and ringing, and a
  bell that is const). Both were weak tests.
- `iphelper`'s stand-in for the registry was private to one test, and moved to `testing/`
  an hour later for `dns-windows`. With it an entry that was marked `survives` since
  the component was made is killed.
- An early version of `ioring_open_test` made a file that nobody could delete, and a
  mutant's run left a folder. Both lay in the temporary directory of the PC until I
  looked.

## The work product

- `console_logger` is one text twice, in `log-linux` and `log-windows`, and only a comment
  keeps them the same. A test that compares the two would hold it.
- Whoever follows the name servers needs two watches, a delay and a comparison. One object
  that rings when the answer of `read_name_settings` is another one would be what that
  user wants. `dns-windows` and the example both write it by hand.
- Nobody has seen Windows report a new name server. The stand-in's assumptions are named
  in `made_up_registry.hpp`, and the virtual machine should check these first.

## Scripts and tools

- `careless.py` tried none of the ten Windows examples in my run ("its test runs no
  program of that name") and still ended with "0 bad". Nothing tried should not look like
  a pass.
- A check that a component's tests leave nothing in the temporary directory: names before
  and after `check.py test`, and the difference as a failure. It would have found both
  leftovers at once.

## Instructions

- "Ask the lead for a fresh reader when the first tests are green" stands in a paragraph
  about real peers in `.claude/agents/vtr-worker.md`, and I passed over it. In the order
  of the end it is not named at all.
- The hook refuses inline Python that only reads a repository file and writes to the
  scratchpad, though its own message says that files outside a checkout are not affected.

## Recommendations

1. **Agent:** in "The order at the end", a line before the mutations: the fresh reader has
   answered.
2. **Rule** (`tests.md`): for a promise with "never", list the fallbacks of the code and
   try the promise in each; a hazard in the README is not a case.
3. **Rule** (`errors.md`): a part that only makes something faster does not make the
   constructor fail; the object says that it goes without.
4. **Tool:** `careless.py` fails, or says so in its last line, when it tried nothing.
5. **Tool:** `check.py test` reports what a test left in the temporary directory.
6. **Code:** a watch that rings only when the name settings are other ones.
