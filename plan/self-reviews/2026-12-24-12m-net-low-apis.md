# Self-review: net-low-apis, and the end of net-low-defects

- Date: 2026-12-24. Phase 12m batch 4: `udp`, `ip`, `ethernet`, `tcp` and `phy` in one
  shape (decision 0240). Branch `net-low-apis`, 39047df9f, merged as 261bca427.
- `net-low-defects` was not merged yet when its review was written
  (`2026-12-24-12l-net-low.md`). It was merged since. One defect of its own kind came after
  it, below under "Rework".
- The lead's notes: conflicts in `PLAN.md`, `libraries/USAGE.md` and 12m's shared item on
  register models; no fixes. `v6::parse`'s change stays. The shared reassembly table does not
  go into `netstack` at 1.6 KB. The boots of `hello_web` and of the GEM image, and
  `linux-aarch64`, are the lead's next check round: their results are not known here.

## Process

The record with whole target programs came before any source, and a reviewer with only the
owner's words read it. That changed the design where it was cheap: seven questions and six
remarks were answered on paper. The rest took under two hours.

What I would do differently:

- **Measure before writing the fast version.** I wrote a loop that copies and sums at once,
  with its overlap rule, a tail buffer, tests and two mutation entries, because one pass must
  be faster than two. It took 1575 instructions where a copy and the existing sum take 1253.
  The benchmark took ten minutes and came last. It belonged before the loop.
- **Try the shared part in its real user first.** `fragment_table` was designed so that
  `netstack` could use it. The trial took five minutes and says 1636 bytes. It ran after the
  table had its tests, fuzz target and README. Before them, the size could still have shaped
  the interface (what `add` returns, who moves the lease).
- **`docs_check.py` before the gate.** See "Rework".

## Inefficiency

- The gate ran twice: 9 min 56 s, then 3 min 57 s. The first failed in its second step, after
  one minute, on a word in a CHANGELOG. With `-k` it went on for nine more, which was right
  for the other steps. `docs_check.py` alone takes seconds and would have said it before.
- `main` was merged six times into a branch of two hours, mostly with conflicts in the
  generated files. The commands are known, so each cost about a minute.
- A timing on a machine with a load of 10 told me two opposite things in five minutes. I
  removed the one-pass loop after the first. What I should have done is read the
  instructions, and leave the time to a quiet window. The lead has queued one.

## Rework

- **The link from before a restart** (`phy`): the lead sent it in from another worker's guide
  reader. I had repaired `status()` in `net-low-defects` for a PHY that is gone, with the
  register descriptions of clause 22 open, and did not ask what the status register says
  between the restart and its start. The simulated PHY restarted at once, so no test could
  see it. A model that is kinder than the chip hides exactly this. It can be told to wait
  now (`an_waits`, `an_hangs`).
- One mutant of `limited_connection` survived: the test sent less after the close than one
  window holds, so data that was never dropped did no harm. Three windows kill it.
- `phy`'s CHANGELOG named the moved file by its old path in backticks.
- The first draft of the record's measurements had an instruction count that no run had
  printed. I saw it when I compared the table with the tool's output, before the commit.
- The freestanding probe first used the simulated MDIO bus, which has a `std::map`. A bus of
  four lines replaced it.

## The work product

- `limited_connection` inherits privately and adds 16 bytes only for those who want a limit.
  A field in `config` would have cost every connection.
- `ip::fragment_table` has no user in an image. Its value is `ip::reassembler`, for programs
  without `netstack`. If `netstack` never takes it, its store parameter is more general than
  anyone needs. Worth a look when 12m's item on `netstack`'s copies is done, not now.
- Two sets of overloads live in `ip`, `udp` and `tcp` until `netstack` changes. A reader of
  the headers sees both. The plan has the item that removes them.
- No test in ctest puts these packets before a foreign TCP or `ping`. I did it by hand, with
  a TUN device in `unshare -rn`, which needs no root. The program has 70 lines.

## Scripts and tools

- **A test against Linux's own network** (`tools/` or `tests/interoperability/`): takes an
  example's packet function, a TUN device in `unshare -rn` and a command (`ping`, `curl`),
  and compares the exit status. The guides say "Linux's `ping` gets its answers", and only a
  person's word stands behind it.
- **`footprint.py diff` against a patch**: `--patch FILE` that builds a scratch copy with it.
  The trial in `netstack` meant editing files in the tree and restoring them by hand.
- **`tools/bench/compare.py OLD NEW --filter`**: two builds of one benchmark in turn on one
  core, minimum and spread, and the load. I wrote that loop in the shell three times.
- `check.py build -p A,B` fails with CMake's "no such preset", while `check.py test -p A,B`
  takes both.

## Instructions

- "Performance claims need numbers" speaks of claims in a README. It should also bind a
  second implementation: no faster variant beside an existing one without a benchmark that
  ran first.
- `.claude/rules/tests.md` or `drivers.md` could say of a device model: for each bit that the
  chip clears or sets by itself, the model can delay it.
- `.claude/agents/vtr-worker.md` names `docs_check.py` for documents-only items and removed
  names. "Before the first gate" would have caught mine.

## Recommendations

1. Rule (`code.md`): a variant for speed is measured before it is tested and documented.
2. Rule (`drivers.md`): a model can hold back every bit that the hardware changes in its own
   time.
3. Agent: `docs_check.py` before the first gate, for every item.
4. Agent: a type that is meant for another component is tried there, in scratch, with a
   footprint diff, before its tests and README.
5. Script: `bench/compare.py`, and `footprint.py diff --patch`.
6. Code: a ctest that has `ping` and `curl` talk to the guides' examples over a TUN device.
