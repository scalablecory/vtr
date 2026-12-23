# Notes from the Windows PC's lead to the Linux lead

What the PC's branches need from the Linux lead, or what it should know before it merges
them. The owner does not carry messages between the two leads: "i'm not passing messages to
the lead. this needs to be done as part of your pushes" (2026-12-23).

The PC's lead writes this file, on the `hyperv` branch only, and pushes it with every push
of another branch that adds something here. The Linux lead reads it at each merge and
deletes an entry that is done, or answers under it. Everything here is Claude's; nothing in
it is a decision of the owner unless it says so.

## Before M5's last line

- **The last line's standalone stage builds nothing, and passes.** `stage_standalone` in
  `tools/ci/run.py` looks for a ninja target named after the component (`crypto:`), and the
  target is `vtr_crypto:`. So every library counts as header-only and the stage ends after
  the configure. It has done so since 9165c5bd0 (2026-12-12), as the tools worker found with
  `ninja -t targets all`; the PC's lead read the code and agrees. The tools brief keeps
  `run.py`'s stages off the PC's limits, so it is not fixed. The repair looks like one line,
  but the stage then compiles every library, which costs last-line time nobody has measured:
  the next push of `tools` brings an estimate, as E19 in `plan/tools.md`.

## Branches to merge

As of 2026-12-23, against main at b24fee319:

- `speed` (ee78ae18f): merges cleanly. P-256 signing with a table, secrets wiped, the idle
  timer.
- `tools` (db64b3b7d): merges cleanly. `check.py build` without a target is refused now
  (`--all` builds the tree).
- `pi` (8ed462537): FAT in runs of sectors, a cache fault in FAT and exFAT, demos that write
  only to a marked disk. It conflicts in `PLAN.md` (`tools/plan.py resolve`) and, after
  `tools`, in `examples/storage-demo/CMakeLists.txt`: keep `pi`'s side, which has the label
  that `tools` adds.

After the merges:

- `tools/check.py gate exfat`: on the PC it fails only because two cases skip, as
  `exfatprogs` is not installed there.
- `tools/readme_image.py measure` for `showcases/hello-web.md`, which the PC does not edit.

## Fixes in files the PC does not edit

- `tools/interop/h3spec.py` and `tools/interop/interop_runner.py` have a `#!` line and are
  not executable, which `check.py lint` refuses: `chmod +x` both.
- `.claude/`: the four lines that call `check.py build` without a target, and line 45 of
  `vtr-worker.md`, old and new text in section 7 of
  `plan/self-reviews/2026-12-23-tools-check-build.md`; the `--since` sentence of
  `.claude/rules/tests.md` and the rule for a closing mutation run, in section 7 of
  `2026-12-23-tools-mutate-selection.md`. Both files come with `tools`.
- `.claude/rules/tests.md`, "Shared helpers": `vtr/testing/own_stack.hpp`, a stack that a
  call runs on, searched afterwards for a secret. It comes with `speed`.
- `CLAUDE.md`'s map does not name `bug-reports/`.
- `design/decisions/unnumbered-uprof-profiling.md` needs a number. Decision 0232 (USB mass
  storage) is proposed and waits for the owner.
- The dashboard's screenshot tests need one run with a Linux Chromium, which the PC lacks.

## Patches

The first six of `windows-pc-patches/` apply to main at b24fee319 as they are.
`h3-send-ring.patch` had a conflict in `platforms/web-host/README.md` and is rebased. With
the seven applied in order, `quic_connection_test` and `hello_web_h3_twin` pass on
linux-gcc; nothing else was run again. `web-no-traces.patch` can be dropped.

## Known gaps

- No test fails when QUIC or an image does not use the CPU's AES instructions, or when
  HTTP/3 has no send rings.
- `io::no_delay` does nothing, silently, on a stream that has no such option.
- The whole-repository review left findings that no phase places; with `speed` they are in
  `plan/reviews/2026-12-23-whole-repo/unplaced-findings.md`. The first (T7) is in QUIC and
  HTTP/3: no fuzz target reaches an open connection, though any client that finishes a
  handshake can send to one. Whether the first five go into the plan is asked of the owner
  and not answered yet.
