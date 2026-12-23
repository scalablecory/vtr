# Self-review: Hyper-V batch 9, memory after a rescind, growing slots, received content

## Header

- Date: 2026-12-23. Task: batch 9 of phase 13g (M9): shared memory after a rescind, VMBus
  slots that grow, NetVSC's slots sized at start, an echo that compares what is received,
  and limits for `hv_hello.py events`.
- Plan item: `plan/phase-13g-virtual-machines.md`, "VMBus", "NetVSC with RNDIS" and the
  compositions; gaps left open there.
- Branch: `hyperv`, not merged to main when this was written. The PC's lead accepted it at
  c6bad8d7a without changes.

## Process

- The numbers from the real host should have come before the design of the slots. The first
  load run showed `send_full` 282 with all 60 slots in use, which settled in two minutes
  whether the change was worth making.
- The echo was built in the image, the twin and the tool before a byte had crossed the
  relay. A stand-in peer through the relay's pipes alone would have shown the standstill
  offline; it cost one real-host run and a wrong first suspect, the image.
- The probe of the older VMBus and NVSP versions was one image and one boot of 28 s, and
  answered two plan items open since batch 2. Such a probe belongs in the first batch.

## Inefficiency

- Closing gates ran one after another in the first items and took over 20 minutes. At the
  end, jobs on separate build directories ran side by side: about 12 minutes for three
  gates, 16 twins on three presets, three fuzz targets and two footprint diffs.
- Polling loops in the foreground, until the lead said to stop.
- `mutate.py --since` and `--only branch` select every entry of a spec whose shared test
  file or fixture changed: 340 minutes estimated for four specs, so none was run, and the
  choice of a subset was left to judgement.

## Rework

- `check.py gate hyperv` stopped at deps because a README edit made while it ran cited
  decision 0201 in a new place. `tools/decisions.py check` takes under a second and was not
  run after that edit.
- `check.py test m1_sim_hyperv` runs that one test, not its 15 variants; the variants
  needed a second job. The output says "1 test(s)", which was read late.
- `random.randbytes(256 MiB)` overflows in Python. It showed only on the real host, as the
  unit test used 3 MiB.
- Tests that counted three leases out needed four after the records got their own.

## The work product

- `hyperv_echo.hpp` serves one session at a time from one buffer, which is right for a
  comparison and wrong for a throughput number. It says so nowhere but in its comment.
- `netvsc_memory` has four leases, each sized by a function of `netvsc_slots`. One lease,
  laid out by the driver, would be a smaller interface. Not worth doing now: one caller.
- `hv_traffic.py echo` bounds what is on its way by a guess (128 KiB) at the size of WSL's
  pipes. The cause of the standstill is inferred, not shown.

## Scripts and tools

- The closing checks for a component and its compositions were typed as shell loops three
  times. A `tools/check.py close NAME...` that runs the gates, the dependants' tests and
  the changed fuzz targets on separate build directories side by side, and prints one line
  each, would replace them.
- `mutate.py --since` could take the functions changed rather than the files: an entry
  whose test file only gained a case elsewhere cannot change its verdict.
- `check.py test 'm1_sim_hyperv*'` or a `--like` in the short help would have saved the
  second job.

## Instructions

- `.claude/agents/vtr-worker.md`: "rerun specs `--since main`" and the lead's 10 minutes
  cannot both hold for a spec with a shared fixture. The rule should say what to do then:
  the new entries, and those whose quoted function changed.
- `CLAUDE.md`'s outer tier, "under 20 minutes", was read as `ci.sh`'s limit and not as one
  on a worker's own closing runs. The lead's message made that clear.

## Recommendations

- tool: `check.py close`, as above.
- tool: `mutate.py --since` by function, or a documented subset rule.
- rule (`tests.md`): a stream test through pipes or a proxy bounds what is on its way, or
  reads and writes in separate threads.
- agent (`vtr-worker.md`): run `tools/decisions.py check` after every README edit that
  names a decision, also while a gate runs.
- prompt: name the real host's questions first in a batch, so that one boot answers them
  before the design.
