# Self-review: StorVSC, the Generation 2 disk, and a keepalive nobody else sends

## Header

- Date: 2026-12-22. Task: batches 4 and 5 of phase 13g (M9). Batch 4 is StorVSC as an
  `io::block_device` (decision 0203) and the VHDX writer (decision 0204). Batch 5 is what
  the reviews asked for: a flush that never vouches for lost writes, NetVSC's keepalive,
  the RNDIS deviations' rulings and the first benchmark numbers.
- Plan item: `plan/phase-13g-virtual-machines.md`, "StorVSC", "The image" and "NetVSC".
- Branch: `hyperv`, pushed at 0d2e38955, not yet merged into main. The PC's lead found one
  data-loss defect in StorVSC by reading 082f8b31b, and had nothing against the rest.

## Process

- **The flush that vouched for another disk's writes was a design fault, not a slip.** A
  write that the host has completed but not flushed is a promise about one disk and one
  cache. I listed the events that break a request (an error, a short transfer, a timeout,
  a rescind) and asked what each does to the request. I never listed what ends our
  knowledge that this is the same disk with the same cache. Asked at the design, that
  question gives the list at once: a reset, a replacement, a disk gone and back, a new
  session. I had handled only the first, because it is the only one a guest driver handles.
- The 86 tests, 54 killed mutants and 571,346 fuzz runs could not find it. Every one of
  them ran on a simulated host that never replaced a disk with writes in its cache, so the
  fault had no way to show. A mutant only asks whether the tests watch the code that is
  there; this code was missing.
- Writing the failing tests first found more than the review had named: a write sent
  before the change and completed after it, a loss used up by a flush that nobody waited
  for, and an `open()` that got the size of one disk and the cache of the other.
- **The keepalive was built before anyone had checked that a host answers one.** The lead
  counts the decision as its own share. Mine is that I knew no guest sends one, wrote that
  into decision 0202, and had OpenVMM's netvsp on disk. One grep and ten minutes of
  reading answered it, and they came after the commit. Had the answer been no, many of
  the 36 new mutation entries and 23 cases would have been for the wrong rule.

## Inefficiency

- The harness forces a report whenever I end a turn, a pause included. Four interim
  reports repeated the same state, and the lead had to read each.
- I ran 37 selected mutation entries, then 5, then 6, then all 119. The whole spec takes
  a few minutes here, so running it whole each time would have been simpler and would have
  shown sooner that older entries now hang.
- The fuzz counts are written in two documents and change with every run. The second copy,
  in 0202's Evidence, had to be found and corrected.

## Rework

- **Two faults were in the test side, not in the driver.**
  - The fuzzer's disk host could complete a request number that it had guessed, before it
    had read that command, and later used the data that the driver had rightly given back
    (ab40c97ff).
  - NetVSC's fixture received without a bound. It relied on the loop running dry, and the
    keepalive's timer keeps a loop going for ever. Three mutants hung instead of failing.
- **`hyperv_bench` did not link for three commits.** An edit lost the space before
  `SOURCES` in its CMake line, which left the benchmark without a source. I built the
  tests by name, so nothing built it until the full gate. The history now has three
  commits that a bisect must skip.
- **Mutant #88 survived because a check was in the wrong order.** `check_ended` received
  first, and the receive gave a late device the time to end. The check that takes no time
  now comes first.
- **Mutant #114 survived because `end()` disarms the timer too.** I first planned to point
  it at another case; the right answer was a case for the time while the device stops.
- Four of the first 55 StorVSC mutants did not build and four survived. Each took one
  more run.

## The work product

- A disk's identity is now spread over `losses_`, `settled_`, `gone_` and the session
  count. One small type, "the writes that this cache still owes", with the four events as
  its only inputs, would have made the missing ones visible. It is worth doing if a fifth
  event turns up, not now.
- The keepalive rests on the document and on OpenVMM. If Hyper-V's own switch does not
  answer, every idle adapter ends after 10 to 12.5 s. The lead's alternative (silence ends
  the device only after a first answer) is ready to be used if the real host shows that.
- What a composition does when either device ends was left open by both batches. The
  drivers say so clearly, but no code had to live with it. Batch 6 is the first that does.

## Scripts and tools

- **A fixture's own faults would show sooner if the model checked itself.** Every access
  the simulated host makes to guest memory could go through one function that asserts that
  the command is taken up and not answered. The second half of that is what ab40c97ff
  repaired by hand. The same function in the switch would serve the receive buffer.
- `vtr_benchmark` accepted a call without a source: the misspelt `SOURCES` ended up in the
  arguments that `cmake_parse_arguments` could not place, which nobody looks at. Refusing
  those when CMake configures would have saved three commits that do not link.
- `mutate.py --estimate` said 94 minutes for the NetVSC spec. It is still far too high for
  small host tests, as batch 3's review says.
- My own `final.sh` now stops at the first failure and exits with it. That kept a failed
  step from being taken for a pass, as had happened in batch 3.

## Instructions

- The worker file says to build "one target at a time, never the tree", and nothing about
  building a component's whole set after its CMake file changes. Building by name is right
  while developing, and it is what hid the benchmark.
- `plan/rules.md` leaves protocol deviations to the owner, and the lead ruled on three. I
  asked before writing that down. The answer (the owner had been asked by name) went into
  the record, which reads better for it.
- What held up: failing tests before the fix, naming what the evidence does not prove, and
  asking when a ruling and a rule seemed to disagree.

## Recommendations

- rule (`drivers.md`): for each promise a driver keeps across calls (an unflushed write, a
  filter, a registration), the record lists what ends it, and each entry has a test.
- rule (`tests.md`): a simulated device can do each thing the list above names. If the
  model cannot do it, no number of tests or fuzz runs says anything about it.
- rule (`protocols.md` or `drivers.md`): before a driver sends something that no known
  guest sends, the peer's source or specification is read for the answer, and the record
  cites it.
- rule (`tests.md`): in a fixture on virtual time, every wait has a bound, so that adding
  a periodic timer cannot turn a failure into a hang.
- agent (`vtr-worker.md`): after an edit to a component's `CMakeLists.txt`, build its
  whole set once (`check.py test --component-set NAME`) before the commit.
- code: the functions in `cmake/vtr.cmake` refuse arguments that they cannot place, and a
  target without `SOURCES`.
- code: the simulated host's memory accesses go through one checked function.
- prompt: a request to pause says whether the worker is to report or only to stop.
