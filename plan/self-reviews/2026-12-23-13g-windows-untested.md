# Self-review: the untested list of the Windows backends

## 1. Header

- 2026-12-23. Phase 13g: the "Not tested" items of `hal/windows/iocp`, `ioring` and `rio`,
  and what growth costs in rio.
- Branch `windows`, c68ce5f6e and f62af2325, accepted and pushed by this PC's lead.
- The lead's notes: `build-test windows-clang` passes 351 of 354, the three
  `web_version_refused` tests failing as before; a trial merge conflicts in `PLAN.md` with
  `hyperv`, and in `PLAN.md` and the decisions index with `pi`.

## 2. Process

- Probing each item before sorting it was right. Two were in the wrong list: a cancel that
  is granted, listed as impossible, works on a network file; and "this machine cannot
  produce it" had stood in the plan for a full disk that takes twenty lines to produce.
- The items had been called impossible when they were written, without a probe. A "not
  tested, because" needs what was tried, or it is a guess that later readers believe.
- The growth benchmark should have come with growth itself. The step of 64 MiB was chosen
  without a number, and held the loop for 4 ms.

## 3. Inefficiency

- Little: the gate ran once (4 min 56 s), the 17 new mutants in two short runs.
- Two probes failed to compile on signatures I had not read again (`turn_until`,
  `connected_pair`), and each failure printed a whole compiler command line.

## 4. Rework

- The first write-protection probe opened a file of root's, and "access denied" looked like
  an answer. A file of the user's own gave the real one. A refusal proves something only
  when nothing else could have refused.
- The first multicast probe set `multicast_loop` on both sockets, so it agreed with the
  header, which was wrong. The next one set each side alone.
- The first growth benchmark measured memory that the page heap had kept from the engine
  before: 1 MiB in 7.6 us, not 31. A step in the table between 1 and 2 MiB gave it away.
- I reran mutation entry 43 believing it was one on the clamp, so the report had to say that
  the two on the clamp had not run. They are 41 and 42, and are killed (after the report).
- Two scratch files of 1 MiB from earlier runs lay in the user's temporary folder. A test
  program that is ended leaves its file; I looked only at the end of this batch.

## 5. The work product

- `refuse_sockets` found a real defect at once (a first rio engine without a descriptor said
  `unsupported`). Each place that opens a socket is worth such a case.
- rio's test declares `refuse_sockets` itself, since it may not include iocp's test header,
  while its CMake file compiles iocp's `loopback_only.cpp`. The helper belongs in a public
  testing header once a third component wants it; not worth doing now.
- The network and write-protected cases depend on WSL's shares. They are skipped elsewhere,
  so on a native Windows machine that coverage is absent, and only the skip says so.
- The one take of 2 MiB that took 4.6 ms is not explained.
- `multicast_loop` has one name and two meanings, on Linux and Windows. A comment says so; a
  portable caller (mDNS) still has to know.

## 6. Scripts and tools

- `like.py`, my scratch script that builds a probe with a test's flags, served for six
  probes. `tools/probe.py` has no way to take a Windows test's flags and libraries; a
  `--like TEST -p PRESET` would replace it, with only the compiler's errors as output.
- `mutate.py --only` takes 0-based indices, and an editor shows 1-based lines after a `[`.
  `--match` on the entry's text would have selected the right ones.

## 7. Instructions

- "Send me the lists before you start only if the first is longer than about two hours" was
  the right rule: it saved a round trip.
- The tests' rule "loopback only" had no word on an address that nobody has. The guard now
  lets 192.0.2.0/24 through to Windows, which refuses it.

## 8. Recommendations

- Rule (`plan.md`): an item "not tested, because it cannot be produced here" names the probe
  that showed it, or says that none was made.
- Rule (`tests.md`): a benchmark of a first use checks that each round gets fresh memory.
- Script: `tools/probe.py --like TEST -p PRESET`.
- Code: explain the 4.6 ms take, if it is seen again.
