# Self-review: VMBus, its simulated host, and what a rescind returns

## Header

- Date: 2026-12-22. Task: batch 2 of phase 13g (M9): VMBus in `hal/hyperv` (versions,
  offers, GPADLs, rings, channel interrupts), a simulated host that NetVSC and StorVSC
  build on, and QEMU's `vmbus-bridge` with `hv-balloon`.
- Plan item: `plan/phase-13g-virtual-machines.md`, "VMBus", ticked with four gaps.
- Branch: `hyperv`, not merged when this was written. The PC's lead reviewed it at
  86e428044 and made one finding: a real host may never answer a teardown after a rescind.
  820996f1e fixes it. The lead approved the rule before it was built, with seven conditions.

### For the lead who merges

- `showcases/hello-web.md`'s image numbers have been stale on main since batch 1 merged;
  this batch adds +0 (`footprint.py diff --symbols` against 36ea55d6f: 0 names differ).
  Recorded and measured: code 1,094,426 and 1,094,554 bytes; "Boot and platform" 29.7 and
  29.8 KB; "Read-only data" 113.6 and 113.7 KB; "Headers and alignment" 2.8 and 2.5 KB.
  `hello_web.efi` stays at 1,464,832 bytes. Refresh with `tools/readme_image.py measure
  --build`.
- Conflicts are likely only in generated text: `design/decisions/README.md`
  (`tools/indexes.py write decisions`) and `PLAN.md` (`tools/plan.py resolve`). The merge of
  36ea55d6f had the first.
- The rings' benchmarks have no numbers yet: the lead takes them.

## Process

- The order was right: sources and notes, the simulated host with the driver, the fuzz
  target in the first commit, then QEMU, the benchmarks, the mutations and the record.
- The rescind defect was a reading error, not a missing source. My notes had OpenVMM's
  answer to a teardown on a revoked channel, and I took one host's code for what hosts do.
  `vmbus_teardown_gpadl` in Linux's channel.c, which I had read, has a comment saying that
  the rescind wakes the waiter. I did not ask why it needs to. Asking of each wait "what
  if this answer never comes, in every state of the channel" would have found it.
- The test "a rescinded channel's memory is withheld if the host says nothing more" showed
  the loss and called it correct. I wrote the test from the rule, so it could not question
  the rule. Nothing asked what happens the tenth time.
- The commit messages settled the question in minutes: "the host does not respond to any
  requests on that channel". I had read the Linux files at one commit and never their
  history. For an unspecified protocol, the history says what real hosts did.

## Inefficiency

- Batch 1's mutation spec was rerun whole at the close-out, though its sources had not
  changed. It took 3 minutes 15 seconds, against about 23 minutes that I had planned for,
  and it found a weak test (below).
- The final gate ran three times: once failed on `vmbus_config` having no `valid()`, once
  passed, and once more after the rescind fix. `gate NAME --only release,lint` after the
  first commit would have caught the first; the worker file says to run it then.
- The four VMBus QEMU tests take under 2 s each, so booting early and often was cheap.

## Rework

- **Rescinds** (above): new state in `offer_slot`, one function in `vmbus_poll.cpp`, ten new
  test cases replacing two, ten new mutants, decision 0201 items 4 and 5 rewritten. The
  cause was one source taken as the rule.
- **`try_receive` returning empty on a ring that was not**, after 64 stray completions, with
  interrupts masked: a bound I added against a hostile host broke the contract with the
  honest one. It now ends only on an empty ring or an error.
- **A waiter that slept on a corrupt ring:** `readable()` learned of corruption in `refill()`
  and did not report it. The fuzz target now checks it.
- **Batch 1's mutant #42 survived**, having been killed before. The test needed one of 2000
  random sleeps to expire within a few instructions. A deadline already past hits that
  window every time. One `[killed]` does not show that an oracle is deterministic.
- **A null `offer` dereference** in `post_share_work`: I put the rescind check before the
  test for a free slot. The first test run crashed, in seconds.
- Two pieces of the first draft of the fix could not act (a `stuck` condition, a reset on
  disconnect). Writing the mutants showed it, and they were removed before the mutation run.

## The work product

- Only `poll()` talking to the host held up: the rescind fix needed no change to any
  coroutine but one second wait in `take_back`. All stages of a share end in one place.
- The one second is a guess in its size, though not in its basis. If the real host shows
  no write after a rescind, it could go for Hyper-V and stay for OpenVMM, but nothing tells
  the two apart yet, so one rule for both is right for now.
- `close()` on a rescinded channel now takes up to a second. NetVSC and StorVSC must not hold
  up a device's removal on it, and they must keep the buffers of packets in flight for the
  same time. The plan's sub-item says so.
- `tests/vmbus_host.hpp` is over 700 lines and will grow with NVSP. Before batch 3 adds to it,
  the rings' host end should move to a header of its own. If the devices become components
  of their own, both move to `include/vtr/hyperv/testing/`.
- The simulated host still comes from the driver's author. The rescind finding shows the
  limit of that: it was as wrong as the driver, in the same place.

## Scripts and tools

- `mutate.py` has no way to run an entry several times. `--repeat N`, reporting "killed 9 of
  10", would show an oracle that depends on timing. I ran #42 three times by hand.
- I wrote `t3.sh` (named tests on three presets side by side, repeated lines shown once) and
  used it throughout. `check.py test NAMES -p A,B,C` with one summary per preset would replace
  it.
- `check.py test` shows no reason when a test binary dies from a signal before it prints:
  only `[FAIL]` and ctest's own lines. "killed by SIGSEGV" in the summary would have saved
  three commands.
- `rewrap.py --check` prints one line per paragraph and does not say how long the line is,
  so old overlong lines hide the new ones. A `--since REV` mode would help.

## Instructions

- The brief asked that every wait be bounded and that memory stay the host's until the
  teardown is acknowledged. Both were met, and the result still lost memory at each rescind.
  A line asking what each bound costs when it is hit again and again was missing.
- Decision 0200 item 10 ("read for facts, written down as notes") names files. It should
  also name the history of the lines that handle a peer's failure.
- `.claude/rules/tests.md` asks for a case for each thing a peer may do. It does not ask for
  the same fault repeated until the slots run out.

## Recommendations

- rule (`tests.md`): a case in which a peer's fault costs a resource also repeats the fault
  more often than there are slots, and checks slots, ids and memory after each round.
- rule (`drivers.md`): a protocol without a specification is established from at least two
  guests and a host where they exist. Where they differ, the record says so and the driver
  assumes the least.
- rule (`drivers.md`): for such a protocol, read the commit messages behind the peer's
  failure handling (`git log -S`, or a search for the message's name), not only the code.
- script: `mutate.py --repeat N`, for entries whose oracle boots an image or depends on time.
- script: `check.py test` names the signal that killed a test binary, and takes several
  presets.
- prompt: a brief for a driver asks what each expired bound leaves behind, and whether that
  adds up.
- code: split the rings' host end out of `tests/vmbus_host.hpp` at the start of batch 3.
