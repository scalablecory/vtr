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
the next worker's brief, rules and tools better, so the process improves between workers
instead of only at reviews.

- **Slots.** One build-heavy worker at a time (the owner, 2026-12-22: two overload the 8
  cores), given `nice`. Light workers (text, research, decision drafts, Python-only tools,
  probes without a tree build) run beside it. The lead builds only small things itself
  (one image, one test), never a tree. (The Windows PC has 32 threads and runs several.)
- **One agent for one area, for two or three batches.** A job in another area gets a new
  agent with a name that says what it does. A long-lived one has been summarized dozens of
  times: before it is replaced it writes a short hand-over file (what is open, what it
  learned that no document says), which the next brief names.
- **Messages do not last; files do.** A standing rule goes into the worker file, not into
  a message to each worker; what must never be broken goes into a tool. A running agent may
  still have the worker file of its start: send it a new rule once, for its `build/brief.md`.
- **Show the owner early.** A guide's first program, a page or a picture goes to them as a
  rough version, before the work around it is finished. It blocks nothing. What nobody
  asked for by name goes to them as one sentence before it is built: what a person comes
  to it for. What somebody has to hear or see in order to choose is chosen from a rough
  page before its code exists, sounds as well as looks, even when each way is cheap to
  build. A design that remembers, asks or stores says in one line who wanted that; if
  nobody did, the version without it comes beside it.
- **A new function names the program that wants it.** The brief's first step is that
  program written with what is there, in another shape too and not only the same shape
  without the function. When a second design fails for the cause of the first, or a line
  limit is passed, ask to see that program again before a third.
- **Keep the slots full.** When a worker reports, merge it, then refill its slot in the
  same turn: the next item in the plan's order or, when that collides with a running
  worker's files, work in an area no worker touches (the header splits of
  `plan/upkeep.md`'s "Code structure" are the standing filler).
- **Merge, then self-review, then file** (section 2): the self-review comes after the
  merge, and its recommendations are filed in the same turn, so the next brief already
  carries them.
- **Tell the running workers.** A merge that lands a tool, rule or fix a running worker
  will use, or that changes files under it (a ratchet, an index), gets a short
  SendMessage to that worker in the same turn: what landed, and what to merge or use.
- **A notification is not a report.** "Waiting on its own background work" means a job
  is still running; wait. A task that shows finished with no report: check its branch
  (`git log main..<branch>`, `git -C <worktree> status`) and ask it for the report; never
  merge on the notification alone.
- **The owner's words go in the same turn,** as said or refined and confirmed, with
  anything you add marked "Claude's reading" (`.claude/rules/plan.md`, "Recording what the
  owner said"). An answer or direction goes to memory, to `plan/rules.md` when it binds
  every session, and to `INTENT.md` when it outlives the task; a scope change goes to the
  phase file; an accepted decision's status changes in its record.
- **Report to the owner in plain terms** after each merge: what landed, measured; what is
  left; what is running. Every decision that is the owner's is a question, with a
  recommendation. One about a deviation carries the RFC's own strongest sentence, which the
  lead looks up in the RFC and not in the worker's record: an answer to a question that
  leaves a MUST out does not cover it, and has to be asked again. Guides and plan lines
  that depend on the answer are written after it.

## 1. The brief

Two leads (Linux and the Windows PC) merge into main. Before a brief, fetch and read
origin's `plan/claims.md` for the brief's items and paths (a claim the other lead pushed
wins), then claim them and push the claim (its protocol); remove the claim in the merge
commit. A worker reserves a decision number with `tools/decisions.py reserve` and checks
origin for it again before its report. Start each worker with the `vtr-worker` agent and
worktree isolation; one build-heavy worker at a time (documents-only workers don't count).
A brief gives its base as a commit id. The prompt is the task and what the repository does
not hold. A brief is a batch (`plan/rules.md`, "Batch the work"): several related items in
one area or feature slice, ordered by feature value (size each item's interface
dependencies first: an item that needs an interface no layer has yet is a batch of its
own), with one gate, repeat-count, mutation and footprint pass and one self-review for the
whole batch; never brief a single small item alone. A brief's scope is fixed when the
worker starts: findings that land under a running worker's plan section go to a new
worker, under another anchor, or the finished part is merged first. A repair that other
workers wait for is committed first and merged alone, before the batch goes on. An item
that asks for a list or a count names who acts on it. Two workers on one component: the
brief says which of them gates it, and after whose merge. A change of one line in many
drivers is a commit of its own, merged first; what can go away and come back (a card, a
cable) is an item of its own, with its table of events against states. A request of the
owner about a page's sample or picture: be sure which program it shows before the brief.
A brief for work on another computer first asks somebody who can look what is there
(`dotnet --list-sdks`, `rustc --version`, `lscpu`); what nobody looked at stands in it as a
question. A limit on what we may install says nothing of what is there.

Before a brief that builds a new mechanism or changes a design is sent, and before a
worker's design proposal is accepted, run the `anti-monkeys-paw` skill on it (the owner,
2026-12-22, chose "Plans and batch merges"). A brief of fixes, tests or moves with no
design choice in it skips this.

**The task.**
- The plan item (phase file and id), the goal, what was ruled out, and the owner's
  current priority. For a tool item, grep the git log and the tool's usage for the
  command it asks for first: it may already exist. A tool item names who uses the tool
  next, and one without a next user waits for that work; one about a wrong number has the
  number measured again before anything is built.
- The owner's words that bear on it, and the findings it acts on, by file and section (for
  a review backlog item, the area note's finding and table, and the exact sections the
  worker owns). A brief fixing review findings takes one or two reports per worker, and
  names the existing tests that assert the behaviour a finding changes. A brief that names
  a test file to extend checks its size limits first (`tools/size/exceptions.json`), and
  says how to pick mutation entries: by oracle test (`mutate.py --test NAME`) when
  `--since main` selects hours of them. A brief that names a test file to extend says "or
  the file for that handler kind" when the kinds' tests are split. What a named test
  proves comes from its checks, read before the brief, not from its name; before a brief
  says something is untested, grep the tests the item names for it (an item's "untested"
  can be stale). A check that code is "as before" a feature names the revision before the
  feature's first commit, not the brief's base. A brief that lists a defect's known causes
  quotes the item's whole "Done when" beside them, so the worker sees what else it covers.
  A brief never asks the worker for `ci.sh outer`, `status outer` or a full gate
  (`vtr-worker.md` forbids running them): the end is `check.py done`, and the brief names
  only what runs before it, while the work is built: format of changed files per commit,
  the dependent components' tests on both compilers for a changed stream or lease
  contract or a header in a shared include namespace, and for http connection coroutines
  `http_frames`, `http_frames_awaited` and linux-clang's `hello_web_memory`. A brief
  that cites a plan id another
  branch may be filing says "merge main before writing the plan entry". A brief that lets
  a dev tool take a new optional dependency says whether the tool still runs without it. A
  brief with a budget says which of scope, checks and speed are fixed and which are open,
  the owner's words on scope beside the goal, and gives every tier the owner's budget
  words cover, not only the one at hand. A brief that bars builds says which claims it
  expects to stay unproven. A brief that says "as X does" names the function or lines in
  X. A brief that runs the interop runner (`interop-runner` label, 40 Docker cases, about
  15 minutes) runs it once, on linux-gcc. A pay-for-use brief names both programs to
  measure: one that uses the changed code without the optional feature, and one that links
  the feature without using the changed code. A brief quotes the plan item's own condition
  and does not put it in other words, and asks for a number of things ("two or three")
  only when each is known to be wanted. Where the brief departs from a plan sub-item's
  text, it says which wins. A brief for something that shows two things beside each other
  (a page, a demo) has the measured difference on real material first, and compares a
  model of a product with what was measured of that product. It quotes a decision's
  failure-path consequences (what is announced or refused when a resource is refused at
  start), and names where out-of-tree test tools are installed
  (`~/.local/opt/<tool>-<version>`). A size target on a witness that also links a change
  the plan asks for (the Linux host's multishot listener) says which wins; a change to a
  shared backend (the ring) names a witness that links the backend without the feature. A
  brief says whether a contract suite it names exists (`ls`), or asks for one. An item
  that adds state or public API is a feature, briefed as one (its design, its own tests),
  not listed among follow-ups. A twin or route test names the request's required headers
  (content type). A gate already runs `ci.sh deps`: ask for it alone only after a change
  since the gate. A size target is given per architecture, from that architecture's
  measurement. A step conditional on something existing (a benchmark) is settled by a grep
  before the brief is sent. A brief that asks what a controller cannot do also asks what
  it demands of its caller and how soon, for every bus of the batch. A condition ("dark
  only while a fresh reading says so") asks for the list of all ways to break it, beyond
  those that the brief names. A brief asking for a test to be made deterministic names the
  boot or input that produces the state, after checking that one exists. A brief that
  wires an external suite asks for a timed sweep of every case before any fix and after,
  how many runs decide "under a minute" for a case whose time varies, and the failing
  check behind each non-success, classified (`.claude/rules/protocols.md`). A research
  brief says that a priority list is an order, not scope, and what to record when a
  primary source cannot be reached (the source tried and "not checked"); it names every
  phase that may need a new item, not only those with one.
- A change to a component that has a `USAGE.md` updates the guide and its examples in the
  same commit and keeps them its best showcase. `check_release.py` fails a branch that
  changes the component's public headers and leaves both alone, unless the branch adds
  `Usage guide unchanged: <why>` to the CHANGELOG: read that reason at the merge.
- For missing template-branch coverage, inspect existing expected-survivor mutation
  entries first; replace an applicable survivor exception with a required kill.
- The decision items that constrain an ABI or a signature the task touches, quoted, not
  only cited.
- A brief for what judges, or for a new word of it, asks for the table of broken inputs
  against words first (`vtr-worker.md`), and names the faults that must never become a
  result, not only the examples that should.
- A mechanism the brief prescribes (a link option on a target, a hook site) comes with
  the invariant behind it and whether the lead verified it; an unverified one is a
  suggestion the worker checks first. A fallback requirement says the outcome it rules
  out ("a defined outcome, never recursion"). The goal of a check, rather than only its
  tier ("format, and prove the diff is comments only"), so the worker can choose the
  cheapest check that meets it.
- The cases a later plan item supersedes, so the worker doesn't build them; for a phase
  meant to close, where a gap with no home goes.
- A section or claim that needs builds or a quiet window to back it: ask the worker to
  report its plan for it first, so the owner can drop it before the cost. A worker that
  waits for the OK first commits something (a scratch plan): a worktree with no commits
  is removed when the worker ends its turn, and the resumed worker cannot make a new one.
- For several items (a tool batch): the smallest first, each committed when done.
- Protocol conformance as "no deviation on input or output" unless a named
  compatibility exception applies.
- For a rule change: grep `tools/` for the literal text first; checked data (a tool's
  vocabulary, `HEADINGS`) wins over prose.

**Checked facts.** Every path the brief names is checked with `ls` before it is sent; an
example path is marked as a guess when a record names the real one. An example output line
is measured against the width rule the brief states. A test named to check new output is
confirmed to produce that output. A brief asking a test to show a failure path cites the
line that handles that failure today, so it does not ask for what the design forbids (a
refused frame panics). After a merge that changes the dashboard's page, its scripts or
`/`, run `tools/screenshots/screenshots.py --unlocked` (about 5 minutes) before pushing. A
measured input is named by its benchmark. A commit to try a tool on is the one that has
the fault, not the merge that brought it. A brief offering a fallback asks the worker to
size every part before starting the first. A sweep brief leaves out items whose plan text
gives a cost over the tier. A flaky-test brief asks for the failed run's console (from a
transcript or saved log) and a deterministic reproduction, not a pass count. Before
repeated reproduction runs, check that failures retain the client operation stage and
relevant server output in retrievable logs. Diagnostic stderr stays separate from response
stdout so it cannot satisfy a response assertion. For a resource-readiness observer, name
the resource the observation consumes and the event that makes it usable by the following
operation; the probe can otherwise recreate the exhaustion it observed. A CI bootstrap
brief identifies the restored cache, state produced in this checkout, installed
prerequisites of its full builds, and available failed cloud diagnostics; a warm local
pass does not establish cold-job readiness. Record installation/version evidence, profile
configuration and actual analysis separately; a documentation-only selection does not
prove native AST execution. Trace the selected test's complete import path before
provisioning only the first missing dependency, and verify imports using the interpreter
actually selected for that test. Distinguish installed package versions and runner
inventories from the executable actually selected by PATH; record its path and full
version in a reproduction. Use the verified inventory to choose an explicitly versioned
external probe, without changing production installer policy just to make a fixture pass.
For an external peer's startup failure, record effective UID and writable state paths with
its executable and package identity, matching the failing environment's privileges. A
diagnostics carrier must have an available retrieval interface for the complete payload;
distinguish that API contract from an observed upload and download on a real run. A
footprint check of a program without a feature names one that links the code it changes
(`nm` first). A brief for a protocol driver lists the deviations it expects one by one,
for the worker to report each as an item of its own, and asks what each expired bound
leaves behind. A brief asks for a closing run's mutation specs by command, not by name,
and states a failure condition as a number. A request to pause a worker says whether it is
to report or only to stop. A brief whose goal step sits behind library changes puts the
goal in its own worker, or orders it first where it can stand alone. A "bytes gone" target
names an image that has the shape it describes. A size target names
`footprint.py diff --symbols` against the merge base: the footprint gates only forbid and
require symbols. A size expectation states its basis, or asks only for the bytes and the
largest symbols (code that run-time paths reach links into every server, cold or not). A
"no larger" promise names the change it excludes or the bytes it accepts (a catch every
spawning server needs adds code to each). When a design rests on "X is what takes the
time", its brief asks for the count of X before the record is written. A change of words
that users read comes with the list of its readers, by what they write (a handler, a
protocol, a driver), and the page that each has open. A brief that changes a primitive
everybody uses (`coro`, `core`, `executor`) says which numbers decide and from which value on the worker
comes back. A batch holds one design item at most: a footprint win-back or a new mechanism
(multishot accept) beside a large rewrite is its own batch, and two devices with an
example each are two. Beside a design that needs a fresh reader stands nothing else that
needs one. A sentence in a record that says what somebody loses is a finding until a
number beside it says how often. A batch of leftover open items is weighed first against
the plan's order: what would a user of vtr miss without it? A true finding about a rare
fault is no reason for a design; refusing or taking out comes first (the owner,
2026-12-28: "Maybe this is getting an inappropriate level of focus"). The brief names the
program in the tree that will call the result, and for a rare fault what a user loses by
a refusal; without either there is no brief. For an interface,
ask for the first ten lines of the user's program, with each name in them explained,
before the table of calls. For input, name one ordinary amount: "a script that sends 200
commands gets 200 answers". For something that starts and ends (a server, a connection),
name three ordinary programs that use it, one of which begins it a second time. A finding
sent with a remedy that changes what a call means is sent as a question. For a tool that warns by a prediction, say how many wrong
warnings end the item; for one that saves time, ask for the case in which it saves
nothing, measured before its design. "Its tests run" says which tests, for a component
that gets a tiny addition only. A brief never asks for a commit's own id inside a file
that commit changes: ask for the commit's subject. A brief names only tools that exist
(`ls tools/`), and for a missing one the scratch recipe. It states what the result must
do, not the method a scratch script used ("modules the guest can load", not
"decompressed"). A requested log or status line names the getter whose value fills it, and
for a line with a width budget the worker reports its worst case in columns before the
design. Plan items are anchored by their quoted first line (with its parent when it
repeats), never a line number, and destinations by the receiving phase's section heading;
a brief that cites plan line numbers tells the worker to merge main first. A brief that
changes a function's signature names the mutation entries quoting its call sites (`grep`
the specs), and one with a footprint target says each layout fix needs another diff of the
unselected image, says whether the target is the total or the hot path, and asks for one
diff per item, not one for the batch. A brief that applies plan edits names its rows, and
the rows another worker holds, by exact first line, and separates a tick (landed, never
ticked) from a close (not done, by decision). A standing rule that changes mid-batch is
sent to the running worker, not left for it to find in a merge. A brief that deletes a
public API asks for its caller count and a stop point before the deletion, and the lead
`git grep`s the users before writing it, so the scope it states is the real one
(`frame_pool_set` held every web-app frame, not only mDNS's). A brief resting on an owner
decision made on numbers asks for them retaken against the current base.

A model-based regression names the publicly permitted state and distinguishes its
generic contract claim from an observed concrete backend event order. Its fixture
must preserve the production operation and completion rules it claims to model.

**Other workers.**
- The busy list: every other running worker's item and the components, files and types
  it changes. A worker cannot find churn in other worktrees; never ask it to look.
- Every merged or in-flight item that touches the task's files, with the instruction to
  merge main as soon as such an item lands.
- Shared files two workers touch (an index table, a README, a plan list): who takes which
  rows. Shared entry points (a host's `run`, a composition's constructor): named in both
  briefs, with which worker owns the signature.
- Findings that several workers append to one plan list: one anchor line per worker,
  committed on main before they start, and named in each prompt.
- A fix to what a check sees (a scanner, a lint parser) lands before work that prunes
  against that check, or the pruning worker checks each vanished entry against the code.
  A scanner fix re-prunes tree-wide, never one component.
- A reserved decision number for each record the task will write: the next free number
  on main after the ones other running workers hold. A drafted record's plan item is
  ticked citing the number, without its status (`plan/rules.md`), with an unticked
  sub-item for the owner's acceptance. A design brief that adds migration steps says the
  worker also updates the record's migration-order item. A brief to reproduce a flake
  names the load it failed under and a way to make it (`stress-ng --cpu 8` or a parallel
  build beside the runs). A migration's steps go callee first (uri before web). A brief
  that asks for an
  `insn.py` number names a benchmark case that exists (`--filter` it first), or asks for
  the case to be written. A brief for a step of a record
  quotes the owner directions that govern it (pages on demand, one spare, ...) where the
  record's text predates them. A brief that names an open owner
  question says to act on neither answer yet. While a design question is with
  the owner, the brief says: measure the options as variants, convert no callers until
  the answer.

**Size and time.**
- When several adapters or policies share a header, name the direction and policy each
  selected consumer instantiates before approving its cost capture.
- Before authorizing reuse of an image as current, establish provenance separately
  for each architecture. Matching source trees and an existing file do not prove
  the artifact was built from those inputs. Prefer the existing named build in an
  owned tree; a foreign read-only artifact needs input/output evidence. Checking
  one embedded payload establishes only that payload's match.
- A size comparison against main at the merge base, with its measure named (`.text` from
  `footprint.py report`), at the first build. A task touching web-host or another shared
  composition header diffs hello_minimal first, then hello_web when the change reaches an
  API `hello.cpp` uses. Name an image as a +0 target only after `nm` shows it does not
  select what changes, and name the items the +0 covers: a correctness fix in a path the
  image runs (a body reader's RFC answer) grows it; when the feature is on by default, say
  how much hello_minimal may grow, or that the worker measures it before the rest and
  asks. A change on the boot path (providers, the page heap) asks for the cost "measured
  and explained", not "+0 or near it".
- A brief that moves or resizes something on a display names the screen sizes it must
  hold at (1280x800 on x86-64, 800x600 on qemu-aarch64's ramfb, the 640x400 minimum) and
  lists every test that reads the pictures, the wasm `website_hello_test` among them.
  It asks the worker to list each preset's screen width and the layout band it falls in
  before the change, so a side effect on a size not named is seen.
- A brief that retimes a lab test (a bound, a start point) gives the whole test a time
  budget, not only its bound, and names the defaults the worker may change for it.
- A brief that states a selection or scheduling rule (which item runs next) asks for its
  worst-case wait under churn, not only its average. When a reader comes back with a
  second finding at one place, the next message asks for another shape first ("how much
  may each have?"), not for a third repair.
- For an item that observes I/O (an event-log mark, a counter of sends), the brief says:
  the wire must not change for the observer; any per-write state behind a static knob
  (pay-for-use); and which libraries outside the batch's list it may change for it. A
  brief that adds event-log records names each record's readers (console, `/log`,
  display).
- Files the task will grow that sit at their ratchet entry (`tools/size/exceptions.json`,
  `tools/lint/ratchet.json` `header-bodies`): "split first, as a move". A split brief
  names the linux-gcc executables to compare as well as the clang images
  (`.claude/rules/headers.md`).
- A time limit by `.claude/rules/tests.md`'s "Time" (ctest's time in `ci.sh build-test`
  linux-gcc), never an ad hoc "under a minute at load N": a worker cannot hold a load.
- A brief asking for `ci.sh build-test` on both linux-gcc and linux-clang budgets about
  45 minutes of the machine.
- A brief evaluating a mutation-time estimate asks for the actual elapsed time and
  rebuilt targets before proposing an estimator change.
- A custom benchmark statistic checks the shared output header too: labels for
  medians must not describe maxima. Report permission and quiet-window waits
  separately from command execution time.
- For forbidden symbols, inspect their kinds and shared addresses before inferring
  linked implementation; alias-summed sizes are not distinct machine-code bytes.

**Kinds of work.**
- A brief for a second system asks for the smallest program there first: can it be
  reached, do the limits hold it (its processors, its files), does it end when told.
- A continuation brief carries one compact current inventory of adopted jobs and
  validation proofs: input revisions/hashes, entry selection, effective presets,
  process ownership and durable terminal artifacts. Establish equivalence before
  reusing results, and authorize only the missing affected checks. Keep this current
  inventory separate from the chronological history so completed jobs cannot look live.
  Assess every member of a combined oracle and its built-object dependency/configuration
  closure; unchanged case bodies or component names alone do not establish reuse.
  Distinguish historical proofs, final runtime inputs and report-only snapshot changes.
  Report missing historical execution metadata early; source equality does not supply
  a missing preset or argv. The lead decides whether the bounded retained evidence
  suffices while independent authorized work continues; missing metadata alone does
  not create an automatic replay or final-handoff hold.
- An allocator or pool brief points at the HAL README's memory and DMA paragraphs
  (`hal/x86_64/README.md`: RAM is mapped 1:1 for DMA). It asks for a table of request size
  against the state of the source before the code: that shows what an oversize request gets
  from an empty pool. "Not slower" names the paths that count, fast or slow.
- A branch that waits for an act of the owner (an install) holds only what needs that act:
  the rest goes to main at once, as a branch of its own.
- A branch kept off main (the `io-prototype` branch): merging main into it is expected,
  and only the self-review is cherry-picked to main. After reviewing its complete
  report and bringing it up to checked main, give the same worker an explicit off-main
  review handoff to trigger its self-review without implying source adoption. Record
  the checked revision, gaps and any merge fixes. Before choosing an old prototype
  as a continuation base, compare its public contracts and main's intervening history;
  determine missing work from the current phase, since main may already carry evolved
  versions of its components. Preserve the original branch when changing the base.
- A reader-policy brief names storage ownership, full-window held remainders,
  prefilled delimiter seams and cancellation cases. Ask for shared header prose and
  member contracts to be checked for assumptions belonging only to the default policy.
  For incremental receive, prove idle-A/ready-B progress before expanding an ownership
  mechanism and count both initial and post-burst retained roots. A shared-group cursor
  ordering claim needs evidence; distinguish a selected per-fd-group implementation.
- A review brief names the earlier reviews of code the subject shares, so the reviewer
  does not read that code again. A fork brief for a library change ends with
  `check_release.py COMPONENT` and `check.py lint` on its files.
- A design-record brief lists the facts to establish (a name clash, whether a handler
  kind exists), not a reading list of whole documents. One that names a type's users
  asks for its internal scratch uses too. A brief for a proposal of several parts asks, in
  the first part, for the first slice that a person can run. A brief for an API's design
  names each kind of user and asks for a compiled example of each. When the owner tells of
  a shape in words, ask for their few lines of code before a second version is written.
- Visual work asks for a zoomed preview (scale 4, chosen text) beside the overview.
- Capture-timing work names each timestamp's observation site and applicable modes.
  Compare first-activity time and full animation duration together, so moving a wait
  does not hide a longer tail.
- A proposal's text fixes go in its move table, not a separate paragraph. A mechanical
  pass over the plan lists, at its top, the moves already approved but not applied.
- Research says whether estimates are acceptable or each figure must be measured; names
  the local sources to read before the web (QEMU 11.1.4's source in
  `~/.local/src/qemu-11.1.4`, its `docs/` and `hw/`; the kernel headers in
  `/usr/include/linux`), the vtr headers and decision records the topic touches, and the
  host-state questions to check first (modules, device nodes, installed peers); asks for
  narrow web fetches and no REST API reference pages; asks for each item's section to be
  written as soon as its research is done; and points at `research/FORMAT.md` as a whole.

**Always:** the session's commit trailers.

## 1b. Quiet windows for measurements

A worker's `MEASURE:` message is a request for a quiet window, which only the lead can
make: the procedure (`PAUSE`, `paused`, `GO`, `done`, `RESUME`) is the `measure` skill's
section 1. Keep the queue in the conversation and the intents in the plan (each request
is an unticked sub-item); open a window at the next lull, within about 30 minutes of the
first request, and batch what is queued. With several workers no lull comes by itself: open
one after every third merge at the latest. Open sub-items that ask for a quiet machine
(`tools/plan.py find "quiet machine"`) join the next window.

## 2. When a worker reports

Read the whole report before merging. Check that each ticked item has its test names and
that each gap is an unticked sub-item.
The report enumerates every changed phase file and whether the lead-owned generated
PLAN update is pending or complete. Verify those files against the diff; regenerate
and check PLAN at the existing no-jobs handoff when needed, without adding an approval
step or inferring that an omitted phase file was unchanged.

Before step 1, run the `anti-monkeys-paw` skill on the batch, unless all of it is
mechanical (moves, renames, regenerated files, measurements). Fix or rebut each finding;
the owner is asked only when their own words don't settle it (the owner, 2026-12-22, chose
"Lead resolves, you break ties"). The merge commit's message says the verdict and how each
finding was resolved.

1. On main: `tools/merge.py start <branch>`. It regenerates the generated files; resolve
   any other conflict by keeping both sides' rows and lines, `git add` the files and give
   the command again. It ends before the commit: edit `plan/claims.md` and the notes,
   `git add` them, then `tools/merge.py commit "<slug>: what it brings"` (its
   Co-Authored-By line comes from `MERGE_TRAILER` or `--trailer`). Fix a status row that
   `plan.py check` notes in the same turn. When a tier or a tool changes what it covers,
   grep `tools/` for its name: messages that promise the old coverage do not conflict.
2. A decision number taken on main meanwhile: `tools/decisions.py renumber RECORD NEW
   --write` (dry run without `--write`) moves the branch's record, its heading, its
   citations and the index; then fix by hand the bare numbers it lists. Do it in the merge
   commit or one right after it.
3. Run the checks of section 3. Fix what fails on main, and note each fix.
4. Resume the worker with the merge notes (below). Use the runtime's task-resumption
   API for a completed worker (`followup_task` in Codex); a queued `send_message`
   alone does not start its next turn. It then writes its self-review and replies
   with the commit.
5. Merge that commit.
6. Only now remove the worktree and the branch (`git worktree remove <path>`, `git branch
   -d <branch>`), and only after the self-review's merge commit exists: a worker whose
   worktree is gone cannot be resumed. In one command chain, a merge that stops on a
   conflict must stop the chain (`&&`, not `;`). A worktree that is kept, so that its
   worker can be resumed, loses its presets' build directories (tens of GB) by
   `tools/merge.py builds --delete NAME`, which says why another one stays; the worker's
   notes in `build/` stay. Under WSL the disk's file on `C:` grows with
   builds and does not shrink by itself: look at `df -h /mnt/c` when you start a worker.
7. File the self-review's recommendations in the same turn, one commit ("File the <slug>
   self-review: ..."). Grep first: a recommendation already filed or done is skipped, and
   one a second worker repeats moves up (say so in the entry). For a measured duration
   finding, query the test name in existing upkeep and phase items; append observations
   to its canonical item before opening a new implementation task. By kind:
   - a rule for one kind of file: `.claude/rules/<kind>.md`;
   - how workers work: `.claude/agents/vtr-worker.md`;
   - how the lead briefs or merges: this skill (section 1 or 2);
   - a tool or script: its bucket's file in `plan/tools/` (`plan/tools.md` lists them), an
     entry "From the <slug> self-review (<date>)", each tool one item with what it fixes;
   - a defect or gap in code: the owning phase's item, as an unticked sub-item;
   - a test that fails only under load: `plan/upkeep.md`'s "Slow and load-sensitive
     tests", with both times;
   - anything that moves scope or changes how every session works: the owner's question,
     in the report.
   A rule or brief line is written as the instruction, with its reason only where it
   would be misapplied without it, never the incident (`.claude/README.md`). Put it
   beside the rules on the same subject, merging with one it extends. A recommendation
   the lead declines is named in the report with the reason.

Then update what the lead owns: the `PLAN.md` status row and "Last updated", and
`plan/history.md` when a phase changes status.

## 3. Checks after a merge

- `tools/check.py done` on the merged tree, then `tools/merge.py push`. It is the same
  command that the worker ran, on the same ten minutes (the owner, 2026-12-28;
  `plan/rules.md`): it repeats nothing that passed at the same inputs in the worker's
  worktree, and says by how much the feature went over. A merge that joins two features
  adds their times, so merge and push one before the next when both are due. For a commit
  of documents alone `tools/merge.py check` (30 s) is enough.
- No `ci.sh deps`, `ci.sh outer` or gate before a push: they are the owner's and a
  milestone's. When nobody waits, and no worker builds, `tools/ci.sh sample 5m` (below)
  and `tools/ci.sh deps` go over what `done` left out; a fault there is main's: explained,
  repaired as work of its own.
- A conflict in a ratchet file that `merge.py start` leaves (`tools/lint/ratchet.json` and
  `tools/check-release/ratchet.json` when a side added entries,
  `tools/size/exceptions.json`, `tools/check-deps/*.json`): take main's side, then run the
  tool's `--prune` on the merged tree. Never hand-merge entries.
- `tools/ci.sh compliance` when the branch changed a matrix or a file one cites.
- When main moved far under the branch, the branch's tests can assert rules that main
  changed meanwhile with no merge conflict (dns's `attempts = 3` against a twin's two
  rounds): look at what `done` names as left out of the branch's own components, and run
  the one that could tell.
- The worker's removed or renamed APIs (its report): grep main for the old names, since
  a branch merged meanwhile may call them.
- A branch that changes what a host puts on the link (a protocol's packets, a timer, a
  join or report) runs the web-app twin's fault matrix after the merge:
  `tools/check.py test m1_sim -p linux-gcc` (seconds). Its rows run fixed seeds through
  seeded loss, so one more packet moves every later drop.
- **The pushed commit's GitHub run**, once it ends (`gh run list --branch main`,
  `gh run view ID --log-failed`): compare its failed tests with the previous push's. A
  failure the plan does not already record is fixed before the next worker starts; a run
  that was red before does not excuse a new one. Read a local run's own `rc=`, not the
  status of a command chained after it.
- A change to a stream or transport's completion behaviour (how many bytes a read returns,
  when a wait ends) runs the application twins too (`hello_web_twin`, `m1_sim`), if the
  worker did not: `done` takes users last, and may leave them out.
- `tools/ci.sh outer` is a full check for the owner and a milestone. A run the budget
  stopped is a failed run, not one to resume: its last line and `status outer` say over
  budget, and the next run redoes its work, so the fix is to the tier (what it builds or
  runs), never a second run.
- After a push, and while no build-heavy worker runs, `tools/ci.sh sample 5m` (tests and
  mutation entries chosen by their history, `plan/tools.md` E30); `sample 20m` when the
  machine is otherwise idle. A failure in a sample is handled like main's: explained,
  filed with its owner, and not a reason to hold the merge.
- **The hello-web showcase** (the owner, 2026-12-15): after a merge that changes
  `examples/hello-web/hello.cpp`, its CMake line, its options or anything the image links,
  update `showcases/hello-web.md` in the same turn: its code block is the file verbatim
  (`ci.sh deps` runs `tools/readme_image.py sources`), the walk-through, the feature
  bullets and the test paragraph say what it does now, the memory table is
  `hello_web_memory`'s output, and "What is in the image" is remeasured:
  `tools/readme_image.py measure --build` (one kvm-x86_64 build of `hello_web`; `--check`
  reports drift without writing; a new namespace goes into
  `tools/readme_image_parts.json` when "Other" grows). Commit it before pushing. The root
  README holds nothing of hello-web but the commands that boot it.
- **Push main** once the checks pass (the owner, 2026-12-15): `tools/merge.py push`, after
  each worker merge, each self-review merge and the lead's own commits that follow. It
  pushes only to `main`, never with force, and refuses when `merge.py check` or the tests
  (`check.py done`, or `merge.py tests --run`) did not pass on these files, or origin
  moved (merge `origin/main` with `start`, check, push). `push COMMIT` pushes one that was
  checked while newer merges stand on top. After a commit of documents alone on a tested
  one, `check` is enough: the tests' results are kept by the content of the code.
  - Join it to what runs before it by that command's own exit status, never a pipe's
    (`tools/check.py done > LOG 2>&1 && tools/merge.py push`). When `git status -sb` says
    `ahead` before a new chain, find out why first: the next chain repeats every check
    that failed.
  - Lessons drafted while a push is pending are stashed for the self-review's merge, then
    popped; never chain a commit after `git stash pop`. Check `git status` for `UU` after
    the pop, and run `git diff --check` before the commit.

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

After five to ten merges, start an `upkeep` pass in a fresh session (`plan/upkeep.md`'s
E3).

## Merge notes, the message that resumes a worker

```
Merged as <commit>. Conflicts: <file: how resolved>. Lead's fixes: <what, why, commit>.
After the merge: <check: result>. Write your self-review now.
```
