---
name: merge-worker
description: The lead's side of delegated vtr work - writing a vtr-worker brief, merging a worker's branch onto main, the checks to run after the merge, resuming the worker for its self-review, and removing its worktree only after that. Use when starting worker agents, when one reports, and before removing any worker worktree or branch.
---

# Delegating to workers and merging their branches

The worker's side is `.claude/agents/vtr-worker.md`: read it once per session, since the
brief only adds to it. Workers cannot see each other; the lead sees all of them, so the
merge is where siblings meet.

## 0. The loop (the project's development process; the owner, 2026-12-14)

The lead plans, briefs, merges and files; workers build. Each worker's self-review makes
the next worker's brief, rules and tools a little better, so the process improves
between workers instead of only at reviews.

- **Slots.** Two build-heavy workers at once (8 cores), each told the machine is shared
  and given `nice`. Light workers (text, research, decision drafts, Python-only tools,
  probes without a tree build) run beside them. The lead builds only small things itself
  (one image, one test), never a tree.
- **Keep the slots full.** When a worker reports, merge it, then refill its slot in the
  same turn: the next item in the plan's order, or, when the next item collides with a
  running worker's files, work in an area no worker touches (the header splits of
  `plan/upkeep.md`'s "Code structure" are the standing filler). The busy list in every brief names the running workers' areas.
  A split brief names the linux-gcc executables to compare as well as the clang images
  (`.claude/rules/headers.md`). A brief that moves plan items names destinations by the
  receiving phase's section heading, and anchors items by their quoted first line, never
  a line number (a first line that repeats in its file names its parent too), and gives
  the owner's current priority. A brief names every merged or in-flight item that
  touches the task's files, and says to merge main as soon as such an item lands (the
  NTP worker merged 11 shared files only at its end), and names the types such an item
  changes, not only its directories (`https_server`'s parameters changed under a worker
  told only "reports.hpp"). A brief fixing review findings takes one or two reports per
  worker (four outgrew one context) and names the existing tests that assert the
  behaviour a finding changes. A review brief names the earlier reviews of code the
  subject shares (web-json's named JSR, json's reader and pointer), so the reviewer does
  not read that code again. A fork brief for a library change ends with
  `check_release.py COMPONENT` and `check.py lint` on its files. A design-record brief lists the facts to establish
  (a name clash, whether a handler kind exists), not a reading list of whole documents.
  A fallback requirement says the outcome it rules out ("a defined outcome, never
  recursion"), not one that may not exist. A brief asking for `ci.sh build-test` on both
  linux-gcc and linux-clang budgets about 45 minutes of the machine.
  A brief that asks for a log or status line names the getter whose value fills it.
  An example path in a brief is marked as a guess when a record names the real one
  (the font brief's path contradicted 0108's). A brief for visual work asks for a
  zoomed preview (scale 4, chosen text) beside the overview. A proposal's text fixes go
  in its move table, not a separate paragraph (one was missed
  that way). A brief for a mechanical pass over the plan lists, at its top, the moves
  already approved but not applied.
- **Merge, then self-review, then file.** Section 2 below: the self-review comes after
  the merge, and its recommendations are filed in the same turn (step 7), so the next
  brief already carries them.
- **Tell the running workers.** A merge that lands a tool, rule or fix a running worker
  will use, or that changes files under it (a ratchet, an index), gets a short
  SendMessage to that worker in the same turn: what landed, and what to merge or use.
- **A notification is not a report.** "Waiting on its own background work" means a job
  is still running; wait. A task that shows finished with no report: check its branch
  (`git log main..<branch>`, `git -C <worktree> status`) and ask it for the report; never
  merge on the notification alone.
- **The owner's words go in the same turn.** An answer or direction goes to memory, and
  to `plan/rules.md` when it binds every session; a scope change goes to the phase file;
  an accepted decision's status changes in its record.
- **Report to the owner in plain terms** after each merge: what landed, measured; what is
  left; what is running. Every decision that is the owner's is a question, with a
  recommendation.

## 1. The brief

Start each worker with the `vtr-worker` agent and worktree isolation; at most two
build-heavy workers at once (documents-only workers don't count). The prompt is the task
and what the repository does not hold:

- the plan item (phase file and id), the goal, and what was ruled out; for a tool item,
  grep the git log and the tool's usage for the command it asks for first (two tool items
  were found already done mid-task, 2026-12-15);
- an example output line, measured against the width rule the brief states before it
  is sent (the owner's mDNS example was 103 columns under a 100-column rule);
- a test the brief names to check new output, after confirming its scenario produces
  that output (`hello_web_qemu`'s image holds a lease from the start and never prints a
  link-local line);
- every path the brief names, checked against the tree with `ls` before it is sent (a
  brief named tools/test-runner/ntp_peer.py for `examples/hello-web/tests/ntp_peer.py`);
- a time limit by tests.md's "Size and time" (ctest's time in `ci.sh build-test`
  linux-gcc), never an ad hoc "under a minute at load N": a worker cannot hold a load
  average (2026-12-16: busy loops raised it only from 4.5 to 5.5 over a 14 s test);
- the owner's words that bear on it, and the findings it acts on, by file and section
  (for a review backlog item, the area note's finding and table, and the exact sections
  the worker owns);
- for a section or claim that needs builds or a quiet window to back it, a line asking
  the worker to report its plan for it first, so the owner can drop it before the cost
  (the showcase's inlining section took 40 minutes of builds and a window, then was cut);
  a worker that waits for the OK first commits something (its plan as a scratch note,
  or the first reading-only fix): a worktree with no commits is removed when the worker
  ends its turn, and the resumed worker lands in the lead's checkout, where it cannot
  make a new one (2026-12-16, the Linux mDNS worker was relaunched);
- the busy list: every other running worker's item and the components and files it
  changes. A worker cannot find churn in other worktrees; never ask it to look;
- the order between a fix to what a check sees (a scanner, a lint parser) and work that
  prunes against that check: the fix lands first, or the pruning worker checks each
  vanished entry against the code. A scanner fix re-prunes tree-wide, never one component;
- shared files two workers touch (an index table, a README, a plan list): say who takes
  which rows; and shared entry points (a host's `run`, a composition's constructor):
  name them in both briefs and say which worker owns the signature (2026-12-14: two
  workers both changed the Linux host's `web::run` and the merge conflicted);
- protocol conformance as "no deviation on input or output" unless a named
  compatibility exception applies ("on output" alone was read as leaving input open);
- a size comparison against main at the merge base, with its measure named (`.text` from
  `footprint.py report`): a baseline taken before editing goes stale when main changes the
  same images; a task touching web-host or another shared composition header diffs
  hello_minimal first, then hello_web when the change reaches an API hello.cpp uses (the
  router gaps worker diffed only hello_minimal and committed a +2.3 KB check), at the
  first build (a template's +10 bytes there cost the streaming-bodies worker a second
  design pass); when the feature is on by default (every router gets it), the brief says
  how much hello_minimal may grow, or that the worker measures it before the rest and asks
  (prepared heads grew it 677 bytes against a "+0" brief, 2026-12-15); name an image as a
  +0 target only after `nm` shows it does not select what changes (a brief asked +0 of
  hello_minimal for paged pools, which it links through the UEFI host, 2026-12-16); for
  a change on the boot path (providers, the page heap) ask for the cost "measured and
  explained", not "+0 or near it" (0113 (a) inlined into `run_on_main_stack`);
  an allocator or pool brief points at the HAL README's memory and DMA paragraphs
  (`hal/x86_64/README.md`: RAM is mapped 1:1 for DMA, found late by the 0113 worker); a
  brief for a line with a width budget (a status or log line) asks for its worst case in
  columns before the design (the NTP status line's server fits only on q35's VGA); a
  design brief that adds migration steps says the worker also updates the record's
  migration-order item (0113 item 13 was left stale); a
  brief that cites plan line numbers tells the worker to merge main first, since main
  moves between the brief and the worktree's base; a brief for a branch kept off main
  (the `io-prototype` branch) says merging main into it is expected, and only the
  self-review is cherry-picked to main;
- for findings that several workers append to one plan list, one anchor line per worker,
  committed on main before they start, and named in each prompt (2026-12-13: parallel
  A2 workers conflicted at one shared line four times);
- the decision items that constrain an ABI or a signature the task touches, quoted, not
  only cited (12g (c) built a two-argument boundary that decision 0107 item 3 had
  already ruled out, and redid it);
- a reserved decision number for each record the task will write: the next free number
  on main after the ones other running workers hold (2026-12-13: two branches both
  committed 0092). A drafted record's plan item is ticked citing the number, without its
  status (`plan/rules.md`), with an unticked sub-item for the owner's acceptance;
- where the brief prescribes a mechanism (a link option on a target, a hook site), the
  invariant behind it and whether the lead verified it; an unverified mechanism is a
  suggestion the worker checks first (2026-12-14: a `--wrap` on throw-trace's own target
  would have reached every web program);
- for a brief with several items (a tool batch), the smallest first, each committed when
  done, so a compaction or a stop loses the least;
- the goal of a check rather than only its tier ("format, and prove the diff is comments
  only"), so the worker can choose the cheapest check that meets it;
- for a phase meant to close, where a gap with no home goes;
- files the task will grow that sit at their ratchet entry (`tools/size/exceptions.json`,
  `tools/lint/ratchet.json` `header-bodies`): say "split first, as a move" (2026-12-13:
  the lan95xx deadline hit the size ratchet mid-task);
- the cases a later plan item supersedes, so the worker doesn't build them;
- for research, whether estimates are acceptable or each figure must be measured. Also
  name the local source trees to read before the web: QEMU 11.1.4's source in
  `~/.local/src/qemu-11.1.4` (its `docs/` and `hw/`), and the kernel headers in
  `/usr/include/linux`. Name the vtr headers and decision records the topic touches,
  to read before the survey, and the host-state questions to check first (modules,
  device nodes, installed peers). Ask for narrow web fetches, and no REST API reference
  pages. Ask for each item's section to be written as soon as its research is done, so
  a context compaction cannot hold the only copy, and point at `research/FORMAT.md` as
  a whole rather than quoting one rule from it;
- for a rule change, grep `tools/` for the literal text first: checked data (a tool's
  vocabulary, `HEADINGS`) wins over prose;
- the session's commit trailers.

A brief's scope is fixed when the worker starts. Findings that land under a running
worker's plan section go to a new worker, not to that one: place them under another
anchor (2026-12-13: seven A2 rows grew into the A5 worker's section mid-task, and it
found them only at merge, which doubled its session).

## 1b. Quiet windows for measurements

A worker's `MEASURE:` message is a request for a quiet window, which only the lead can
make: the procedure (`PAUSE`, `paused`, `GO`, `done`, `RESUME`) is the `measure` skill's
section 1. Keep the queue in the conversation and the intents in the plan (each request
is an unticked sub-item, so a compaction loses nothing); open a window at the next lull,
within about 30 minutes of the first request, and batch what is queued. Open sub-items
that ask for a quiet machine (`tools/plan.py find "quiet machine"`) join the next window.

## 2. When a worker reports

Read the whole report before merging. Check that each ticked item has its test names and
that each gap is an unticked sub-item.

1. On main: `git merge --no-ff <branch>`. Resolve conflicts by keeping both sides' rows
   and lines; the usual places are plan lists, index tables and the registry. PLAN.md's
   generated "What's left" section: `tools/plan.py resolve` (takes a side, regenerates,
   stages; resolve the phase files first). After
   every merge that changes phase items, run `tools/plan.py write` (two clean merges can
   still leave it stale) and `check`; its notes flag a
   status row that no longer matches its phase (fix the row in the same turn).
2. A decision number taken on main meanwhile: renumber the branch's record (`git mv`, its
   heading, its row in `design/decisions/README.md`, every citation: `grep -rn
   "decision NNNN\|NNNN-" --include=*.md --include=*.hpp --include=*.cpp --include=*.txt`),
   in the merge commit or one right after it.
3. Run the checks of section 3. Fix what fails on main, and note each fix.
4. Resume the worker (SendMessage, its agent id) with the merge notes: the conflicts and
   how they were resolved, the lead's fixes and their causes, anything that failed after
   the merge, the merge commit. It then writes its self-review and replies with the
   commit.
5. Merge that commit.
6. Only now remove the worktree and the branch (`git worktree remove <path>`, `git branch
   -d <branch>`), and only after the self-review's merge commit exists: in one command
   chain, a merge that stops on a conflict must stop the chain (`&&`, not `;`), or the
   worktree goes while the merge is still open (2026-12-15). A worker whose worktree is gone cannot be resumed: on 2026-12-13 four
   self-reviews were lost that way.
7. File the self-review's recommendations, in the same turn, one commit ("File the
   <slug> self-review: ..."). Grep first: a recommendation already filed or done is
   skipped, and one a second worker repeats moves up (say so in the entry). By kind:
   - a rule for one kind of file: `.claude/rules/<kind>.md`, with the incident that
     motivated it in a few words;
   - how workers work: `.claude/agents/vtr-worker.md`;
   - how the lead briefs or merges: this skill (section 1 or 2);
   - a tool or script: `plan/tools.md`, an entry "From the <slug> self-review (<date>)"
     beside the others, each tool one bullet with what it fixes;
   - a defect or gap in code: the owning phase's item, as an unticked sub-item;
   - a test that fails only under load: `plan/upkeep.md`'s "Slow and load-sensitive
     tests", with both times;
   - anything that moves scope or changes how every session works: the owner's question,
     in the report.
   A recommendation the lead declines is named in the report with the reason.

Then update what the lead owns: the `PLAN.md` status row and "Last updated", and
`plan/history.md` when a phase changes status.

## 3. Checks after a merge

- `tools/ci.sh deps`. It reconfigures itself when the build manifest is stale (about 75 s),
  and runs `tools/decisions.py check` (Governs lines and item citations, which a merge of
  two branches can break when neither did alone), `tools/lint/source_lint.py --all` and
  the tool tests.
- A conflict in a ratchet file (`tools/lint/ratchet.json`, `tools/size/exceptions.json`,
  `tools/check-release/ratchet.json`, `tools/check-deps/*.json`): take main's side, then
  run the tool's `--prune` on the merged tree. Never hand-merge entries. A finding the
  branch added that is still new fails, which is the point.
- `tools/ci.sh compliance` when the branch changed a matrix or a file one cites.
- When the merge joined two branches that both changed code (a conflict, or main moved
  under the worker), `tools/mutate.py --since HEAD^2 --quiet` reruns every entry whose
  file or oracle main's side changed since the worker's tip (`HEAD^1` would select the
  whole branch, which the worker already ran: 615 entries after tools batch 3). Run
  `--estimate` first; it takes the tree's mutate lock, so not while a worker runs
  mutations in the main checkout. Skip it for a merge with no code on one side.
- The worker's removed or renamed APIs (its report): grep main for the old names, since
  a branch merged meanwhile may call them.
- A branch that changes what a host puts on the link (a protocol's packets, a timer, a
  join or report) runs the web-app twin's fault matrix after the merge:
  `tools/check.py test m1_sim -p linux-gcc` (seconds). Its rows run fixed seeds through
  seeded loss, so one more packet moves every later drop: the IGMPv3 merge left the loss
  rows failing on main for a day, found by a worker's gate and bisected (2026-12-16).
- `tools/ci.sh outer` in the background after the merges of a batch, and `tools/ci.sh
  status outer` before calling a feature done.
- **The hello-web showcase and the root README's teaser** (the owner, 2026-12-15): after a
  merge that changes `examples/hello-web/hello.cpp`, its CMake line, its options or
  anything the image links, update `showcases/hello-web.md` in the same turn: its code
  block is the file verbatim and the README's is an excerpt of it (`ci.sh deps` runs
  `tools/readme_image.py sources`), the walk-through, the feature bullets and the test
  paragraph say what it does now, the memory table is `hello_web_memory`'s output, and
  "What is in the image" and the README's size line are remeasured:
  `tools/readme_image.py measure --build` (one kvm-x86_64 build of `hello_web`; `--check`
  reports drift without writing; a new namespace goes into
  `tools/readme_image_parts.json` when "Other" grows). Commit it before pushing.
- **Push main** once the checks pass (the owner, 2026-12-15): `git push origin main`,
  after each worker merge, each self-review merge and the lead's own commits that
  follow. Only `main`: never a `worktree-agent-*` branch, never a force push. A push
  refused because `origin` moved means the owner pushed: fetch, merge, check, push. A
  failing check means fix first, then push. Gate the push on the check's own exit status,
  never on a pipe's: `tools/ci.sh deps > LOG 2>&1 && git push ...`, then read LOG's last
  line; `ci.sh deps | tail -1 && git push` pushes whatever `tail` returns (2026-12-15: a
  failing deps run was pushed that way). Read the job's exit status before anything else:
  a chain whose push was skipped leaves main ahead, and the next small commit's push then
  carries the unchecked merge out (2026-12-15: a README size drift reached origin so;
  again 2026-12-16, when a `tail -2 | head -1` read of the job printed a blank line and
  hid `rc=1`). Read the line starting `rc=` itself (`grep '^rc=' OUTPUT`), and when
  `git status -sb` says `ahead` before a new chain, find out why first.
  Lessons drafted while a push is pending are stashed for the self-review's merge, then
  popped: never chain a commit after `git stash pop`. A pop that conflicts leaves markers
  in the file and the chain commits them (2026-12-16, a 12c plan file); check `git
  status` for `UU` after the pop, and run `git diff --check` before the commit.

Then act on the report's lists:

- **Copied or adapted code:** put a "mirrored in `<path>`: change both" comment at both
  copies, or add the extraction to `plan/upkeep.md`.
- **The same kind of thing added twice** (a fake, a test helper, a config convention) by
  two branches of a batch: reconcile them before merging the second, while both reports
  are at hand.
- **Shared index files edited:** check that each branch's rows survived the merge.
- **Upkeep items completed:** tick them in `plan/upkeep.md` or the phase file.
- **Decision records added:** list them in the session's report to the owner, who
  accepts them.

After five to ten merges, start an `upkeep` pass in a fresh session (`plan/upkeep.md`'s E3).

## Merge notes, the message that resumes a worker

```
Merged as <commit>. Conflicts: <file: how resolved>. Lead's fixes: <what, why, commit>.
After the merge: <check: result>. Write your self-review now.
```
