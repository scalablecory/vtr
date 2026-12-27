# Self-review: drivers for firmware and hypervisors in one call

- **Date:** 2026-12-26. **Plan items:** `virtio`, `hyperv` and `uefi` in
  `plan/phase-12m-apis-from-examples.md`; decision 0265.
- **Branch:** `worktree-agent-a7aad6d5ded42b15f`, e65f64df0, merged as cafa262e2. After
  it, one commit with the real host's answers and three small repairs.
- **The lead's notes:** no conflict but `PLAN.md`, no fixes in the code. windows-clang,
  linux-clang, kvm-x86_64's tests, three image probes and the outer tier (631 s) passed. A
  real Hyper-V ran both images as the simulated host had predicted.

## Process

- The target programs came first, as text in the record, and a reader saw them before any
  mechanism. That changed `read_file`, `run`'s end and the frames, when it cost only
  sentences.
- The end of `run` was built as a list of steps, and then a fresh reader found some twenty
  faults in it: a promised "Restart" lost to a late failure, a panic without memory for a
  frame, a silence that never aged. The second form, one end with one table of who wins,
  came out of that. I should have written the table (how the program ended, how the
  devices stopped, how the leave went) before the first line of `src/guest.cpp`;
  `drivers.md` and `tests.md` both ask for one.
- The model was as wrong as the driver in two places: a late OPEN answer reached the next
  channel of the same number, and an unload forgot memory. A run of thousands of random
  machines with one invariant (no memory is given back while the host may write to it)
  found more than my named cases. It came from the reader; it should have been my second
  test.

## Inefficiency

- The closing gate ran twice, about 20 minutes each time for its two calls. The first
  failed on things that a minute would have shown hours earlier: three sources without a
  tidy profile and `virtio_footprint`.
- One gate call failed at once because `check.py gate` has no `-j`, which `check.py test`
  has.
- `uefi_read_file_fuzz` was "clean" after 60 s with 110 inputs. Nobody looked at the count
  until the end. With a smaller pool in the fixture it makes 974,492.

## Rework

- **`virtio_footprint`**, on three compilers. `guest.hpp` had declared `class open_scope;`
  in `namespace vtr::exec`, so the scan of namespaces took `exec` for hyperv's own. The
  brief for workers leaves footprint tests to the gate, and hyperv's own gate passed,
  since the fault shows in other components. `plan/tools.md` has the same trap for `http`
  and `vtr::alloc` (G15); the tool that would say so is not built.
- **`m1_sim_hyperv_host`**, a twin that expects a count of withheld pages, was wrong from
  the commit that made the bus keep the driver's 39 pages. I ran it only after the closing
  gate. The rule was there ("also rerun the composition twins"), and I had it on a list of
  what had not run, not on a list of what to run.
- **"Known on main, not mine"** was in my report for three tests that I had not looked at.
  One of them does not fail always: it passed 6 of 6 times, and four old logs show in a
  few minutes that the product does the right thing and the test's pattern does not allow
  one line. I had copied the sentence from the plan.
- **My first repair of the gate's test** replaced the wrong clock and passed. Only a build
  made slow by hand showed that the old and the new fixture behaved the same. The proof
  came after the repair; it belongs before.
- "Restart" in Hyper-V Manager cuts the power. The comments and the guide had said that it
  asks; the source of the host's side said otherwise.

## The work product

- `guest::run` throws, returns a wish, returns the program's value and leaves the rest to
  `trouble()`. Each rule has its reason, but its comment is 20 lines. If a second kind of
  machine gets a `run`, the rules should be a type of their own, with the table as its
  test.
- A device that `run` was not given is still found out after ten seconds. The guide's own
  first program shows the call that can go wrong. A machine that knows its devices by
  their constructor would need no list; that is the open item I would take first.
- hello-web's adapter and `kept_adapter` do the same thing twice until the Linux lead's
  file is changed.

## Scripts and tools

- **`check_deps` or `source_lint`: a namespace that only a forward declaration opens.** It
  would have named `guest.hpp` in the first precheck. Better still, the scan in
  `tools/registry.py` takes a namespace as a component's own only when something is
  defined in it.
- **`campaign.py`: a warning below some thousand runs**, or below a tenth of the target's
  last count. "clean" after 110 inputs reads like "clean" after 3 million.
- **A list of what else reads a component**: `check.py list --users hyperv` with the
  twins, the images and the compositions' tests. I found `examples/web-app/sim` and
  `examples/hello-web/sim` by grep, at the end.
- `check.py gate` could take `-j`, or say which command has it.

## Instructions

- "A component's footprint tests [...] leave them to `check.py gate`": right for its own,
  but a changed public header can break the footprint test of a component that never names
  it.
- "When you change a library's behaviour, also rerun the composition twins" stands under
  "Quality" and in no list of the end. It belongs in "The order at the end", before the
  gate.
- "A finding that is known on main" has no rule. Wanted: look at the log before the
  sentence goes into a report, and name the line where it is filed.

## Recommendations

- tool (`tools/registry.py`): a forward declaration does not make a namespace a
  component's own.
- tool (`tools/fuzz/campaign.py`): say when a run made very few inputs.
- agent (`vtr-worker.md`, "The order at the end"): the twins and the other users of a
  changed library run before the gate.
- agent (`vtr-worker.md`, "Your report"): a failure called old is one whose log was read
  and whose entry in the plan is named.
- rule (`tests.md`): a repair of a test that depends on the machine is shown by making the
  machine slow on purpose, with the old and the new fixture.
- rule (`drivers.md`): a driver with shared memory gets a run of random machines with one
  invariant beside its named cases.
- code: a device registers with its machine, so that `run` needs no list.
- owner: a polite stop in the Hyper-V runner, for `shutdown_requested`.
