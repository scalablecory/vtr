# Self-review: Registered I/O's waiting slot and the quiet numbers

## 1. Header

- 2026-12-23. Phase 13g: `cause_of` that never ends the program, `iocp::port`'s end and
  its refused binds, `stream_options::slot_bytes` in `rio`, and the benchmarks of five
  Windows components from a quiet machine.
- Branch `windows`, 6672acd85 to 31a6404d6, pushed by the lead at that commit.
- The lead's notes: accepted; a trial merge with `pi` (d25605330) conflicts only in
  `PLAN.md` and the decisions index, and eight Linux test programs pass on it. Finding
  that the slow reads are Windows on a new file, not the ring, was worth the time.

## 2. Process

- The slot's rule should have been written as a table of traffic patterns (exchange, bulk
  one way, bulk echo, idle after each) before the code. I found two of the rows by
  measuring, after the first version.
- Reading a hung process's stack settled the 58 hung runs in one look. Until then I had
  guessed at lost completions.
- The benchmark programs were rehearsed before the quiet window, so the window took four
  minutes. The rehearsal did not catch the wrong number below, because I looked at
  whether the cases ran, not at whether they agreed with each other.

## 3. Inefficiency

- **The gate on the wrong presets.** `check.py gate` ran for components that exist only on
  `windows-clang` with its default Linux presets, and I stopped it after 530 s at "no
  ctest tests built". With `--presets windows-clang` all four components took 393 s.
- I compared with the local `main`, which was old, and prepared to report that there was
  nothing to merge. `git fetch origin` comes first.
- `window.sh` itself left about 7,300 ports in TIME_WAIT, by its TCP benchmarks.

## 4. Rework

- **The benchmark's file.** `ioring_bench` made its file and measured at once. For about a
  second after a file is made, Windows serves its unbuffered reads one at a time, so the
  case that ran first took 87 us and the others 7. "Registered memory is 15 times
  faster" nearly went into the README. The day before, another case had run first and hid
  it. The benchmark now waits 3 s.
- **An explanation written down before it was tested.** I put "dirty cache, so flush it"
  into a comment in the source. Flushing did nothing. A plain Win32 probe that measured
  over time showed the real pattern in one run; it should have come first.
- **The slot's first rule** went back to the slot on every write, which would have kept a
  bulk echo in 1 KiB pieces for ever.
- **The first bulk measurement** never started from the slot, since its warm-up ended with
  a large receive. It showed no loss where there was one.
- **The tests' connected pair** left its accept waiting when the connect failed. That, not
  the library, was the hang.

## 5. The work product

- `~port` now panics where it used to wait for good. The panic names the cause, which the
  silent wait did not.
- `flowing` and `paused` are two flags for one state with three values. An enumeration
  would read better; not worth a change alone.
- One case stays slower: bulk after one earlier transfer, both ends on one thread, 17.3
  against 14.5 us. It is an open item, with the reason.

## 6. Scripts and tools

- `check.py gate NAME` knows from the registry which presets have the component. It should
  take those as its default, or refuse before it builds anything.
- `check.py test -p` takes one preset where `gate --presets` takes a list. The two names
  and forms cost a retry each time.
- `window.sh` (build check, load before and after, N rounds, a time limit, medians) was
  written for this list only. `tools/perf` could take a list of benchmark programs and do
  the same.

## 7. Instructions

- `vtr-worker.md` says to run `check.py gate NAME` and nothing of components that no Linux
  preset has.
- The `measure` skill asks for a quiet machine and a recorded load. It does not ask for a
  second order of the cases, which would have shown the file's effect at once.

## 8. Recommendations

- script: `check.py gate` defaults to the component's own presets.
- skill (`measure`): run the cases in two orders, or one case first and last; a number
  that depends on its place is not a number. For files, say how old the file is.
- rule (`code.md`): a comment that gives a cause cites the probe or the source that showed
  it.
- agent (`vtr-worker.md`): `git fetch origin` before comparing with main on a machine that
  is not the lead's.
