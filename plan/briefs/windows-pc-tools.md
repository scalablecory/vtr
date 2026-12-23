# Brief: the requested tool changes, on the Windows PC

For the Claude Code session on the owner's Windows PC, beside the work of
[windows-pc.md](windows-pc.md), which it does not replace. Read this file first, then
`CLAUDE.md`, `.claude/rules/tools.md`, `tools/README.md` and [plan/tools.md](../tools.md)
(its intro, "Priority" and the buckets a batch takes). Written at the owner's request:
"the windows PC has additional bandwidth available now. I'd like to ask it to work on
building out tool changes that have been requested" (2026-12-23).

## The task

Build the requests at the top of `plan/tools.md`'s "Priority" list, highest value first,
in batches of related items (the owner, 2026-12-21: batch the work): one bucket, or two
related buckets, per batch, with its tests, mutation runs and self-review once per batch.
Every change is tested in `tools/tests/`. A request is a statement of the defect and its
evidence; the fix it names is a suggestion, to check first (`.claude/rules/plan.md`).
When a request turns out done or overtaken, tick it in `plan/tools.md` with the commit,
or "obsolete: <why>", in a commit of its own.

A suggested order, from the priority list; the PC's lead may regroup within it:

1. E1, E3, E4, E5 and G1: the CI runner's help and refusals, `ci.sh deps`'s summary and
   kept logs, the two tool tests that fail under load, the tiers' last line, and the
   executable bits. Small and cheap; E1 alone cost a worker 1201 s.
2. I1, I2: `tools/fuzz/campaign.py` builds only the named targets and keeps hand-written
   seeds; a fuzz run in one line.
3. A1 to A5: `mutate.py`'s selection (`--since` by line or function, large selections
   said, compile before any oracle, skip what is proven, estimates from measurements).
4. B1 to B3, then B22: `check.py test` and `build` (no silent whole-tree fallback,
   `--repeat N`, several presets in one call; a past revision's binaries).
5. D1, D2: `footprint.py diff` with one cached base for several targets and presets, and
   the merge base by default.
6. C1 to C3: the gate's standalone step, `check.py precheck`, `gate --changed`.
7. Then down the list: A6, A7, H1, F1, B4, D3, and the rest of each bucket.

Bucket O is not tool work: leave it to the Linux lead.

## The shape

The session on the PC is the lead for this task, as for the others: it briefs
`vtr-worker` sub-agents, each in its own worktree, reviews their reports and diffs, has
each write a self-review after its batch, and pushes the branch (the `merge-worker`
skill, with the changes under "How the work reaches main"). One worker builds one batch
at a time on the branch `tools`. A second worker may take a batch in a bucket no other
worker touches, on a branch of its own that the PC's lead merges into `tools`. Give each
worker `nice`, and say the machine is shared with the PC's other workers; hold one when
the load stays above the core count.

The PC's other free worker takes phase 12k (`plan/phase-12k-review-speed-findings.md`, M6,
accepted 2026-12-23): items 1, 2, 6 and 9 now, on its own branch; items 3 and 11 wait for
M5's last line (that file's "The owner's answers"). While M5 lasts, this task and 12k run
one worker each, and the PC commits the review behind 12k to `plan/reviews/`.

## Linux, and what the PC can test

The tools are Linux tools: work in the PC's WSL2 Ubuntu, as `windows-pc.md` ("Setting up
the PC") says, and test on its Linux presets, linux-gcc and linux-clang, as the PC's
patches to the tree's tools were tested.

- A tool's unit tests run on fixture trees, never on the checkout, with every output path
  passed in (`.claude/rules/tools.md`); its mutation spec,
  `tools/tests/<tool>_mutations.json`, runs those tests under `mutate.py --cmd`. A new
  entry counts only once `mutate.py` shows it `[killed]`.
- A tool that drives QEMU (`tools/test-runner/qemu_run.py`, `tools/kernel_vm.py`) is
  tested first with QEMU mocked or replaced by a stand-in process, as
  `tools/tests/test_kernel_vm.py` and `tools/tests/test_qemu_command.py` do; then once for
  real in WSL2 with KVM (`ls /dev/kvm`) and the pinned QEMU, on kvm-x86_64 with an image
  that already exists, such as `boot_smoke`. A tool that needs a network namespace lab
  (`tools/netns/`) is tested on fixtures; its real run happens only where WSL2 gives
  unprivileged user and network namespaces. A real run the PC cannot make is an unticked
  sub-item, "not run on a real QEMU" or "on a real lab", for the Linux lead.
- An item the PC can test only on Windows stays out of a batch.
- When a request gives a "before" number (a duration, a step count, an entry count),
  measure the same command after the change on the PC, with the load, and record both in
  the tick. The PC is not the Linux machine: say which machine each number is from.

## Files to keep off

- **Held, until the Linux lead says they are free** (a worker on the Linux machine is
  changing them now): `tools/interop/` and its tests (`tools/tests/test_h3spec.py`,
  `tools/tests/test_interop_runner.py`, `tools/tests/interop_runner_mutations.json`,
  `tools/tests/h3spec_mutations.json`); `examples/hello-web/tests/`
  (`hello_linux_test.py`, `h3_fetch.py`, the QEMU script `hello_qemu_test.py`); and the
  items that depend on them, `plan/tools.md`'s J1 to J7 (`interop_runner.py --sweep`, the
  single case list and the hello-web script options).
- **Never edited:** `tools/hooks/` and the `.claude/` settings, which are configuration.
  The rest of `.claude/`, `CLAUDE.md` and `plan/rules.md` are the Linux lead's: a rule,
  skill or agent file a change needs goes in the batch's self-review.
- **`tools/ci/run.py`'s stages and tier budgets** change only where a request names them
  (E1 changes its argument handling, not its stages).
- **The other tasks' tools:** `tools/hyperv/` and the Windows parts of `tools/check.py`
  (the Windows preset in lint and the standalone step) are task A's and B's; build beside
  them, not in them.
- **Interfaces:** add options; don't change or remove what an existing option or output
  does, since skills, rules, READMEs and the other workers' scripts call it. A request
  that needs a changed behaviour lists every caller first (`plan/rules.md`, "Library
  obligations"), converts those outside `.claude/` in the same commit, and names the
  `.claude/` ones in the self-review.

## Plan files and records

- Tick each item in `plan/tools.md` in the same commit as its work, rewording its first
  clause to what landed, with the test and the mutation spec named; each gap is an
  unticked sub-item under it. A ticked item moves to its bucket's "Done" list.
- A new request goes under the bucket it fits, with the next free id, and adds no new
  heading, so the Linux lead's filing of lessons merges cleanly.
- `plan/tools.md` is the only plan file this task touches: no phase file and no
  `PLAN.md`.
- A changed tool's row in `tools/README.md`'s table is updated in the same commit; a new
  tool adds one row, in place, without reflowing its neighbours.
- A decision record, where a tool needs one (a new third-party dev tool does: `CLAUDE.md`,
  "From scratch"), is numbered 0231 to 0233. These three come out of task C's range in
  `windows-pc.md` (0230 to 0234), which keeps 0230 and 0234. A record is proposed until
  the owner accepts it (`plan/rules.md`, item 6).

## The gates, per batch

On `tools` with main merged in:

- every changed tool's tests in `tools/tests/` (`python3 -m unittest` on its test files),
  `tools/check.py lint` on the changed files (which runs `tools/lint/py_lint.py`), and
  each changed mutation spec's new entries (`mutate.py --spec SPEC --only new`, or
  `--only branch` once committed), all killed or with a recorded reason;
- after a change to `rewrap.py`, `tools/lint/rewrap.py --selftest-tree`; after a decision
  record is cited in a tool, `tools/decisions.py check`;
- `tools/check-deps/docs_check.py`;
- `nice tools/ci.sh deps`, alone (it runs every tool's tests; a concurrent run overwrites
  its log);
- the self-review, below.

## How the work reaches main

- The branch is `tools`, made from main. The PC's lead merges main into it at least once a
  day and before each push, and pushes only that branch: never main, never a force-push.
  The Linux lead reviews it, merges it into main with `git merge --no-ff`, runs
  `tools/ci.sh deps` and pushes main, as for the PC's other branches.
- Commit each coherent unit with its tick. Every commit message ends with the attribution
  lines the session's instructions give.
- When a batch is ready, push it, with what the Linux lead must know in
  [windows-pc-notes.md](windows-pc-notes.md) (the owner, 2026-12-23, in `windows-pc.md`,
  "How the work reaches main").

## The self-review, and the report

After each batch's merge the worker writes a self-review in `plan/self-reviews/` (the
format is `plan/adhoc/README.md`'s "Self-reviews"), named
`2026-MM-DD-tools-<batch>.md`.

The report to the owner, for the Linux lead, per batch:

- what landed, item by item, with its commits;
- the time saved, measured, where the request gave a before number: before, after, the
  command and the machine;
- the items found already done or obsolete, and the commit or reason each was ticked
  with;
- what was held or left open, and the real QEMU or lab runs not made.
