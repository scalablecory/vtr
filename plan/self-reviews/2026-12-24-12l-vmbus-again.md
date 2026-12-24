# Self-review: vmbus-again, the Hyper-V guide's second start in one boot

- Date: 2026-12-24. Phase 12l, batch 13c's open item on the diary. Branch `vmbus-again`,
  e79c53215.
- The lead's notes: merged; the only conflict was `PLAN.md`, which is generated. The
  lead's four candidates (message slot, unacknowledged message, SynIC, hypercall page)
  were all wrong, and so was the batch's name.

## Process

The demo's image printed only its result, so three failed boots said "the host did not
answer in time" and not who. A trace of every bus message with its time, kept in memory
and printed at the end, showed in one boot that the bus was fine and the time service
silent. Then one image that opened the service eight times with different gaps replaced
eight images. That order was right: measure, then the model, then the test that fails as
the host does, then the cure.

What I would do differently: ask the service twice in a boot in decision 0209's batch,
when its rules were first established from other projects' sources. Linux and OpenVMM say
that a reading comes every 5 s. Neither says that the 5 s outlive the channel.

## Inefficiency

- Three probe images left a variable of the one before in place (`dbg_close_early`), so
  one boot of 22 s answered another question than the one asked. It showed the withdrawn
  service by accident.
- Two boots with a reset said nothing about the time before it. The runner loses the first
  text after a reset, `tools/hyperv/README.md` says so, and I had not read that line.

## Rework

- `hal/hyperv/CMakeLists.txt`: an Edit whose text ended in a space lost it, and CMake
  stopped at `hyperv_time_sync_fuzzSOURCES`. The same happened to a comment in the traced
  example. An edit should not end in a space.
- The first draft of the evidence in decision 0209 said "1 ms to 4.5 s" and "20 openings",
  from memory. The logs said 0 to 1 s, and five boots of up to eight. I counted again
  before the commit.
- The guide's own comment said "Ask once", and its demo asked twice. The reason it gave
  (the memory) was not the one that mattered, so nobody missed the rule.

## The work product

`read_host_time` leaves the rule to its caller: a comment, a hazard, and an optional that
the guide passes about. A holder that asks once and answers from then on
(`hv::boot_time`, whose `now()` waits only the first time) would make the mistake
impossible. It would also take `told` out of the guide's `vm_devices`. Worth doing with
the wanted `hv::machine`, not before.

The simulated host waits 5.01 s, in the middle of what was measured (5.00 to 5.01 s). A
deadline of exactly 5 s therefore always fails there, and only mostly on the real one.
That is the strict side.

## Scripts and tools

- The trace was 30 lines written by hand, for the second time in this phase. A
  compile-time hook in the bus, empty by default (each message sent and heard, with the
  time), would serve the next question about a real host. It must cost nothing when unused.
- `hv_run.py` has no count: I wrote the loop of ten boots three times and read ten lines
  each. `--repeat N`, with one line a boot and a last line "10 of 10, 0.6 to 0.7 s, 0
  empty consoles", would do.

## Instructions

- The brief offered candidates and called them "all unproven", and asked for the time at
  each step. That wording is why none of them was built.
- `.claude/rules/drivers.md` lists what ends a promise that a driver keeps. It does not ask
  what the host remembers of an earlier session. That question would have found this.

## Recommendations

- rule (`drivers.md`): for each service of a host, try it twice in one boot, over a new
  channel and over a new connection, before its model is called complete.
- script: `hv_run.py --repeat N`, as above.
- code: `hv::boot_time`, with the wanted `hv::machine`.
- code: a message trace hook in `hal/hyperv`'s bus, if a third question needs one.
