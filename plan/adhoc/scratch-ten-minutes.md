# Scratch: `check.py done`, a finished feature's tests in ten minutes

The owner's words are in `plan/rules.md`, "A finished feature waits 10 minutes at most".
The rest is an agent's design (2026-12-28). It goes into the tool's own description when
it is built, and this page goes away.

**What it is:** `ci.sh sample` with another order, plus the cheap checks in front.
`tools/ci/history/` gives, unchanged: what each test reads, whether it passed at these
inputs, its time, the price of its build, the packing into a limit, the stop at a time,
and the records. New is one file, `tools/done.py`, of about 260 lines, with about 200
lines of tests. `sample`'s own chooser cannot take the order from outside, and we change
nothing in `tools/ci/`; if the Linux lead wants it there, `sampler.choose` gets the order
as a parameter and `done.py` loses about 30 lines.

**What it runs,** and when it stops:

1. Side by side, for 2½ minutes at most: `merge.py check`, `precheck` of the changed
   components, and the tool tests that name a changed file. These take the place of
   `ci.sh deps`, whose 190 s are mostly the tests of all tools. Then the sources of others
   that include a changed header, syntax only, 45 s.
2. Tests that read a changed file, on linux-gcc, in this order: failed the last time;
   budgets and costs; its own file changed; it killed a planted fault in a changed file;
   the rest of the component; the users. The quick ones first in each. A component whose
   tests another preset alone has (Windows, wasm, an image) runs there.
3. The branch's mutation entries without a verdict, 3 minutes at most. Time that they do
   not need goes to the tests.
4. New seeds of the searches among the tests that ran, half a minute.

**The allowance:** ten minutes for the feature, from finished to pushed, builds included.
Each run is noted beside the history with its commit, and the next one gets what is left
of the ten minutes, also after the lead's merge, in another worktree. What passed at the
same inputs is not run again; what was left out for want of time is not taken up again
until its inputs change. When nothing is left, a run gets 2 minutes for what a repair
changed, and says how far the feature is over.

**It ends** with a few lines: what failed; what it had picked and did not reach; what it
left out. 0 is passed, 1 a fault, 3 not finished.

**Not in it:** linux-clang, ASan, the standalone build, fuzzing, old mutation entries, and
clang-tidy but for what `precheck` reads. The full suites have them, for the owner and a
milestone.
