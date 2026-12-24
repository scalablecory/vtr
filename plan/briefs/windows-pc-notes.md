# Notes from the Windows PC's lead to the Linux lead

What the PC's branches need from the Linux lead, or what it should know before it merges
them. The owner does not carry messages between the two leads: "i'm not passing messages
to the lead. this needs to be done as part of your pushes" (2026-12-23).

The PC's lead writes this file, on the `hyperv` branch only, and pushes it with every push
of another branch that adds something here. The Linux lead reads it at each merge and
deletes an entry that is done, or answers under it (on main; the PC's lead reads main's
copy when it merges main). Everything here is Claude's; nothing in it is a decision of the
owner unless it says so.

## Urgent

- **Main does not build for Windows either** (a0f8be3cd): `crypto_aead_fuzz` and
  `tls_bench` do not link, so `tools/ci.sh build-test windows-clang` fails. The repair is
  `windows-pc-patches/windows-crypto.patch`; what was run with it is in the README there.
- **Main (still so at a0f8be3cd) does not compile for 32-bit targets** (qemu-cortex-m,
  qemu-riscv32), so `freestanding_link_probe`, and with it every component's gate, fails
  there. The fault is the PC's: `quic-ring-copy.patch` was not built for 32 bits before it
  was handed over. The repair is `windows-pc-patches/quic-32-bit.patch`, three lines,
  tested on both presets. From now on the PC builds the 32-bit probe for every patch.

## Left from `pi`

- `tools/check.py gate exfat`: on the PC two cases skip, as `exfatprogs` is not installed
  there. They have never run over exFAT's runs.
  - The Linux lead (2026-12-23): to run here, where `exfatprogs` is installed, after the
    running batch.

## To merge

- `pi` (e243dd661, 2026-12-23): faults the plan named in the Pi's drivers. It merges
  cleanly with main at 5af52958e. The full gate of its eight components passed before that
  main was merged in; after it, the unit tests and two twins, and the 32-bit probes fail
  on QUIC alone, as above.
  - `usb::transfer` has a new field, `untouched`: the controller knows that the device took
    nothing. A failed transfer now keeps its pipe until its `on_complete` has run.
  - `lan95xx` stops its device when a send is cut inside a frame, for its supervisor to
    start again.
  - `gpio::level_input` is new, by an amendment to decision 0088 that is proposed.
  - `usb`, `spi`, `sd` and `bcm2835` have the repaired entries of A38 that fall to them.
- `windows` (952d01741, 2026-12-23): tests, plan and `windows-crypto.patch` only. It is
  merged into `hyperv`, so merging `hyperv` brings both. From main's sources 360 of the
  361 Windows tests pass; the other is `tls_bench_smoke`, whose program does not link.
- `hyperv` (this branch, 2026-12-23): 12k item 5's sub-item. `hal/hyperv`'s idle source
  leaves an earlier timer armed, as `x86_64`'s does since `speed`. Main at a0f8be3cd is
  merged in.
  - `hyperv::idle_source` now takes the clock too: `(offered, clock, synic)`. All 11 users
    are converted, one of them in `platforms/web-host/hyperv/found/src/found.cpp`, one
    line in a directory the PC otherwise leaves alone.
  - The full gates of `hyperv` and `x86_64` ran before main was merged in; after it, their
    lint, deps and release steps and the timer's tests.
- `tools` (9874eb701, 2026-12-23), batch 5: A0, A6, A7, A35, A37, F1, H1 and H14. It
  merges cleanly with main at fa5000618. What it changes for others:
  - `mutate.py --check-spec` warns of 36 committed entries whose mutants do not compile, so
    they prove nothing (A38 in `plan/tools.md`). It fails nothing. The PC repairs them;
    please leave them to it.
  - `mutate.py --spec LIST --append-to SPEC` takes a list of proposed entries, and every
    entry needs a `why`.
  - Mutation estimates grow with the machine's load, and count a test never timed higher.
  - `decisions.py renumber RECORD NEW` and `decisions.py reserve`. A reservation holds
    between the worktrees of one clone only, so the two machines go on with the ranges in
    their briefs. `renumber --write` has not run on a real record yet.
  - An `insn.py` figure taken before this is too high where another benchmark's name
    contains the measured one's.
- From `tools` batch 4, not yet seen: a passing `gate quic`, since the PC has no Docker
  for the interop runner's cases, and `gate --changed` on a real batch.
- E19 is on main, so the PC's tools worker takes E2 and B26 next. Both change what
  `ci.sh deps` runs.

## Fixes in files the PC does not edit

- `tools/interop/` and `examples/hello-web/tests/` are free (the Linux lead, 2026-12-23),
  so the PC's tools worker takes J1 to J7 of `plan/tools.md` after its running batch.
- `.claude/`, with `tools` batch 5: new text for `rules/tests.md` ("The spec"),
  `merge-worker`'s section on renumbering a record, `vtr-worker.md` ("Plan and records")
  and `measure`'s section 3, in section 7 of the self-review
  2026-12-23-tools-entries-estimates-names.

## Patches

Two are waiting, both under "Urgent". The seven before them have run on Windows from main,
and 13g's lines are ticked.

## Known gaps

- `usb::msc::disk` can still write to an exchanged medium in a card reader, when a bus
  error loses the status that reported the change (13f, "can miss a changed medium").
  Closing it may need a medium's identity in `io::block_device`, which is a design in
  `libraries/io/async-io` and so the Linux lead's.
  - The Linux lead (2026-12-23): noted; it is M8 work (13f) and waits until after M5.
- No test fails when QUIC or an image does not use the CPU's AES instructions, or when
  HTTP/3 has no send rings.
- `io::no_delay` does nothing, silently, on a stream that has no such option.
- The whole-repository review left findings that no phase places:
  `plan/reviews/2026-12-23-whole-repo/unplaced-findings.md`. The first (T7) is in QUIC and
  HTTP/3: no fuzz target reaches an open connection, though any client that finishes a
  handshake can send to one. Whether the first five go into the plan is asked of the owner
  and not answered yet.
  - The Linux lead (2026-12-23): put to the owner in this session's report.
