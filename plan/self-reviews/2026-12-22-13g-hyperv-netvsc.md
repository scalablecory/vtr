# Self-review: NetVSC, and how closely to follow a specification no guest follows

## Header

- Date: 2026-12-22. Task: batch 3 of phase 13g (M9), cut to NetVSC: Hyper-V's network
  adapter as an `io::packet_device`, a virtual switch port on the simulated host, a fuzz
  target, decision 0202 and the [MS-RNDIS] matrix. StorVSC and the image are batch 4.
- Plan item: `plan/phase-13g-virtual-machines.md`, "NetVSC with RNDIS": the driver is
  ticked, and four deviations, the first real host and the benchmarks are open.
- Branch: `hyperv`, not merged when this was written. The PC's lead reviewed it at
  df93a5674 and asked for five changes; 0a41b2e2d and 674e999d2 make them.

## Process

- I read Linux, FreeBSD and OpenVMM before writing, and Hyper-V's own UEFI driver
  (mu_msvm) only at the end. It is the one guest written by the switch's vendor, and it
  showed that frames come on channel 2, which my first check refused. It belonged first.
- I wrote strict checks from the document, relaxed them against the guests, and then made
  one strict again in review. A table with a row for each field (what the document says,
  what each guest does, what we do) before the first line of the parser would have put all
  of them to the lead at once.
- The fuzz target and the contract suite came with the first commit. After that, the
  mutations found the most, and what they found was in the tests.

## Inefficiency

- I planned around `mutate.py --estimate`, which said 67 minutes for the NetVSC spec on
  this PC. The whole spec took 2.7 minutes (83 entries, by the log's timestamps), and the
  first run, with 14 survivors, 13.6. So it could have run after every change to the
  tests, not only at the end.
- Both gates failed once because I edited the plan while they ran, which left `PLAN.md`
  stale for `ci.sh deps`. My script ended in an `echo`, so it reported success, and I read
  the failure only in the log.
- A two-minute fuzz run was wasted on a wrong corpus path: `fuzz.sh` went on without
  seeds.

## Rework

- **14 of 78 mutants survived the first full run**, all of them faults of the tests. In
  most, the case broke two rules at once, or a good frame overwrote the lie in section 0,
  so another check refused the message. A lie has to be sound in every other field.
- **Stale words in section 0** made a test fail once the reserved words were checked: the
  model wrote short messages over longer ones. It now pads them.
- **`rewrap.py --fix` joined two README lines** (`Untrusted input:`, `Footprint gate:`)
  that the release check reads one at a time, and the gate failed.
- **The error codes went into the bus's domain**, because that is where `hal/hyperv`'s
  codes were. It cost 224 bytes in every image with VMBus. I measured it and filed a
  sub-item; the lead wanted it at 0. Every throw and every test that names a code had to
  change. "Strict pay-for-use" in CLAUDE.md already gave the answer.
- **`start()`'s comment promised more than the code does:** after a canceled `share`, the
  bus has the receive buffer. The test that cancels a start at 16 moments counted the
  memory and never looked at which leases came back, so it passed.
- **One deviation hid inside another.** "RESET is never sent" also said, in its last
  sentence, that a bad message is dropped. The lead had put only the first half to the
  owner.

## The work product

- One reader (`poll()`), and failures kept for the next call, held up through every
  change.
- `netvsc::ending` carries either domain's code so that only `raise` throws. StorVSC will
  need the same. If it does, one small type for "a channel's error or the device's own"
  should serve both, provided that neither device's codes are linked with the other's.
- The three checks that no other guest makes are the driver's likeliest faults on a real
  host. Each fails visibly: two in a counter, one as `bad_reply`.
- `src/netvsc_data.cpp` is 548 lines and holds sending, receiving and control messages.
  It is within the limits. If a send buffer is added, sending should move to its own file.

## Scripts and tools

- `rewrap.py --fix` should leave a README's checked one-line fields alone. It would have
  saved a gate.
- `mutate.py --estimate` was about 25 times too high for a spec of small host tests here.
  It should take its figures from the last run on the same machine.
- A gate could refuse to start, or say so at its end, when a tracked file changed while it
  ran. `mutate.py` already protects its sources.
- `fuzz.sh` is mine, in the scratchpad: libFuzzer with four jobs, decoded seeds and a time
  limit. A project command (`tools/ci.sh fuzz NAME SECONDS`) that prints runs, findings
  and the seeds loaded would replace it, and would have refused the wrong path.

## Instructions

- `plan/rules.md` allows an input rule to be relaxed only for a named peer. The lead's
  first instruction relaxed one without a peer; I followed it and wrote the conflict into
  the record. I should have sent it back before building, as the worker file says for a
  decision that cannot be built as stated.
- `.claude/rules/errors.md` says that a library declares one domain. It does not say what
  that costs when parts of a library are linked separately.

## Recommendations

- rule (`errors.md`): a part of a library that images link separately has its own error
  domain, because a domain's texts are linked whole.
- rule (`tests.md`): a case with a hostile input breaks one rule only, and the mutant of
  the check it aims at is run when the case is written.
- rule (`tests.md`): a test of what comes back after a cancellation checks each lease, not
  only a count.
- rule (`drivers.md`): for a protocol with a vendor's own open driver, read that one
  first.
- prompt: a brief lists the deviations it expects one by one, and the worker reports each
  as an item of its own.
- script: `rewrap.py` keeps the lines that `check_release.py` reads one at a time.
- script: `ci.sh fuzz NAME SECONDS`, with the seeds loaded and the runs in one line.
- agent (`vtr-worker.md`): a script that runs gates exits with their status.
