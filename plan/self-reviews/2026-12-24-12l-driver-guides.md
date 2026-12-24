# Self-review: the USB and storage drivers, their guides, and the BCM2835's wait

**Header.** 2026-12-24, one worker, eight branches: `usb-frames-3` (merged as
`7a09264f6`), `xhci-defects` (`077b733bc`), `xhci-pc` (`b771515fc`), `xhci-exchange`
(`da471ec46`), `shared-bus` (`5f4d43816`), `root-watcher` (`a113b90fa`), `driver-guides`
(phase 12l, batch 15; merged without conflicts) and `sdhci-wait` (written before its
merge). The lead sent `sdhci-wait` back out of `driver-guides`: a wait that only the
BCM2835 needs had been given to every SDHCI controller, 2 KB in an image that has no use
for it.

None of these drivers has met its hardware. What stands behind them is QEMU, models of
the registers, data sheets and Linux's drivers. `ti`'s parts are not in QEMU at all.

## Process

- **The second reader of a guide belongs before the gates, not after.** The reader who
  holds the page against the code found defects in drivers whose tests, mutations and
  gates were already green. Each such finding cost new tests, new mutation entries and
  another gate. Start that reader as soon as the draft exists. I repeated the mistake at
  the end: `ti`'s first gate ran beside its readers, and one of them found that
  `measure()` can return the conversion before, so `ti` was gated twice.
- **Give that reader the data sheet.** That defect needed Table 7-6 of the TMP117's: what
  clears a flag, and what is not said to clear it. The model had the flag right, and no
  test left a result unread before it measured.
- **Run `footprint.py diff` after the first edit of each driver.** It caught one growth of
  288 bytes at once. The wait in `sdhci` was measured only at the end of the batch, when
  ten inlined copies of it were already in every image.
- **Read Linux's driver for the chip before writing the model.** The lost write of the
  BCM2835 is in `sdhci-iproc.c` and in no text about SDHCI. A model written from the
  standard alone agrees with the driver and says nothing about the chip.
- **Ask for a claim before touching a driver's source** when the task is its guide:
  by the plan's notes, eight of batch 15's eleven guides led to a change in a driver.

## Inefficiency

Where a gate's time went:

| Gate | Total | Largest steps |
|---|---|---|
| ten components | 16 min 03 s | deps 82.6 s, standalone dwc2 70.8 s, standalone bcm2835 69.3 s, asan dwc2 56.9 s |
| usb, sdhci, bcm2835, virtio | 7 min 37 s | deps 118.3 s, standalone bcm2835 60.7 s |
| cadence, lan95xx, e1000, usb | 7 min 43 s | deps 2 min 41 s, asan builds 77.7 s |
| nvme's gate of three | 9 min 34 s | |
| sdhci, ti, sd, sdio | 6 min 33 s | deps 87.6 s, asan sd 32.5 s, lint 28.9 s |
| nvme, sdhci, ti, sd, sdio, all built before | 4 min 43 s | deps 79.6 s, release sdio 16.1 s |
| ti alone | 2 min 56 s | deps 2 min 00 s, lint 34.7 s |
| bcm2835 alone | 6 min 17 s | deps 2 min 31 s, standalone 59.6 s, lint 50.6 s |

- One component alone costs 3 to 6 minutes and ten cost 16: `deps` and the standalone build
  are most of a small gate, and `deps` checks the whole tree each time. Gating
  components one by one is the slow way; one gate for the batch is right.
- `deps` took between 83 s and 161 s for the same work, by what else the machine ran.
- In the ten-component gate the builds were 81 s (gcc), 2 min 05 s (clang) and 3 min 14 s
  (asan): asan is the largest single part.
- Main moved three times while `driver-guides` closed, and each merge cost a gate again.
- `check.py precheck` had named a release failure that I did not read before starting a
  gate of 16 minutes.

## Rework

- **`sdhci`'s wait.** Cause: I took "harmless to the others" for "free to the others". It
  is now `bcm2835_emmc<Bus>`, a type around the bus, and `kernel_sd_pci_demo` pays
  nothing for it. A defect of one chip belongs in the type that names the chip.
- **The converted example that did not compile.** I changed eight users of the bus and
  built most of them; `sdio_pi.cpp` failed in the last job. All users of a changed type
  belong in the first build.
- **`Footprint gate:` lines lost** in two READMEs: `rewrap.py` joins a gate line to the
  next paragraph unless it ends with a full stop.
- **Stale mutation entries** after rewriting a line. `mutate.py --check-spec` right after
  the edit finds them; it does not see case names that a macro makes.
- **A mutation entry that still applied and proved nothing.** The shutdown fix in `sdhci`
  moved the card waiter's call into `close_all`. The same line stayed in the early return,
  so `--check-spec` was content, and the entry's case no longer reached it. Only a run of
  the whole spec showed the survivor, a batch later: after a function is split, rerun that
  function's entries, not only the changed ones.
- **A guide's program that wrote over a stranger's block.** `nvme_keep` read a mark, did
  not find it, and wrote its own record all the same. Two readers passed it, because the
  model's drive was full of zeros and the output looked right; the lead's intent review
  found it. A search of the other guides found the same in `block`'s scores and in
  `flash`'s settings and log. `sdhci_blocks` refused, but its output never showed it.
- **Six guides did not say what they allocate** or how large a frame is, which are the
  owner's first two questions about a coroutine. The numbers were there for the asking:
  `tools/frames/frames.py list` on the guide's own example, a second for each. One was a
  surprise: 10,064 bytes in `nvme_first`, for the partition table it holds.
- **Weak oracles.** One mutant of a deferred error survived because the test had written
  nothing when the error came, so there was nothing to lose. A test of a lost write needs
  a write before the fault.
- **The model `ti_voltage` printed the values one line late**: the setter's call was an
  argument of the same `printf` that read the pin, and the two compilers order arguments
  differently. The `.out` file, checked under the second compiler, caught it.

## The work product

- **One defect was in four drivers:** nvme, virtio's disk, sdhci and the SDHOST. Reset or
  shutdown resumed a waiter while its own loop still held a reference into the state; the
  resumed caller could start a request, or destroy the driver. The cure is the same
  everywhere: release everything first, then resume, by identifiers copied beforehand.
- The sweep, one line for each driver:

| Driver | Reset and shutdown |
|---|---|
| virtio disk, sdhci, bcm2835's SDHOST | fixed |
| nvme | fixed; its waits for the controller's reset were safe |
| e1000, virtio: the wait for the reset itself | fixed; e1000's waiters were safe |
| xhci, dwc2 | safe |
| cadence GEM, virtio-net, lan95xx, usb's cdc-ecm | safe |
| hyperv storvsc and netvsc | safe |
| designware axi_dma_queue and ssi, bcm2835 dma | safe |
| pl011, gpio, pwm | safe |
| windows iocp and ioring | safe |

- **A limit that is reported as `canceled`** misled four callers, each of which took it
  for their own cancellation. An expired bound needs a code of its own.
- Patterns worth a test in each USB class driver: an IN transfer cut short that still
  delivered bytes, and `closed` arriving before the first start.
- Patterns worth a test in each disk driver: a deferred error, and a unit attention, both
  of which mean that an earlier write is gone.
- Still weak: nothing tells a program for a Pi that it left `bcm2835_emmc` out. It works
  in QEMU. A board type that hands out the controller already wrapped would close that.

## Scripts and tools

- `usage.py sync` and `check` say nothing about a marker with no fence below it: the
  block is silently absent. They should refuse it.
- The formatter joins a `// guide:` marker with the comment after it when that comment is
  too long; the guide then loses the block.
- `footprint.py diff` shows section sizes, and a kernel image's `.text` moves in steps of
  2048 bytes: +96 bytes of symbols read as +2048. A line "symbols +96, the rest is
  alignment" would have saved the explanation each time.
- `tools/probe.py` does not say that a program using pages needs `system_pages`.
- A mutant that does not build costs a compile pass; `--check` before the run finds it.

## Instructions

- `.claude/rules/drivers.md` lists what a driver must do on an expired bound, but not
  what it must do before it resumes anyone. Four drivers had that wrong.
- `CLAUDE.md`, "Strict pay-for-use: an unselected feature adds no code": it does not say
  that a workaround for one chip is such a feature. It is.
- The `usage-guide` skill puts the readers after the checks. See Process.
- The shell-edit hook also stops harmless uses around `plan.py resolve`; resolving in
  one command and committing in the next works.

## Recommendations

- rule (`drivers.md`): "On reset, failure or shutdown, release everything, then resume,
  by copied identifiers: a resumed caller may start a request or destroy the driver."
- rule (`drivers.md`): "A workaround for one chip is a property of its bus or host type;
  the others pay nothing, and a test counts it."
- rule (`drivers.md`): "Read Linux's driver for the chip, not only the standard, before
  writing its model."
- skill (`usage-guide`): both readers start from the first draft that builds.
- skill (`usage-guide`), a line for what a program must show: "A program that writes to a
  medium writes only where it finds its own mark, or where a person has said so by name. A
  block of zeros is not free. Its output shows the refusal, on a medium that holds
  something of somebody else's."
- skill (`usage-guide`), a line for each guide that awaits: "At the first `co_await`, one
  or two sentences: what allocates, what does not, and how large the frames are, with
  Clang and with GCC (`tools/frames/frames.py list` on the example)."
- skill (`usage-guide`), a line for the opening: "Say first what only this library gives;
  then, in plain type, when something else is the better way."
- skill (`usage-guide`), a line for the second reader: "Give it the data sheet. For each
  flag that the driver waits for, ask what sets it, what clears it, and what happens when
  it is already set."
- script (`usage.py`): refuse a marker without a fence.
- script (`rewrap.py`): never join a line that starts with a README field.
- script (`footprint.py`): name alignment as such.
- script (`check.py gate`): skip `deps` when the tree is the one it last passed on.
- code: a Pi board type that hands out its SD controller as `bcm2835_emmc`.
