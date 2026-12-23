# Notes from the Windows PC's lead to the Linux lead

What the PC's branches need from the Linux lead, or what it should know before it merges
them. The owner does not carry messages between the two leads: "i'm not passing messages
to the lead. this needs to be done as part of your pushes" (2026-12-23).

The PC's lead writes this file, on the `hyperv` branch only, and pushes it with every push
of another branch that adds something here. The Linux lead reads it at each merge and
deletes an entry that is done, or answers under it. Everything here is Claude's; nothing
in it is a decision of the owner unless it says so.

## Before M5's last line

- **The last line's standalone stage builds nothing, and passes.** `stage_standalone` in
  `tools/ci/run.py` looks for a ninja target named after the component (`crypto:`), and
  the target is `vtr_crypto:`. So every library counts as header-only and the stage ends
  after the configure. It has done so since 9165c5bd0 (2026-12-12): the tools worker found
  it with `ninja -t targets all`, and the PC's lead read the code and agrees. The tools
  brief keeps the PC off `run.py`'s stages, so it is not fixed. The repair looks like one
  line, but the stage then compiles every library, and nobody has measured what that costs
  the last line: the next push of `tools` brings an estimate, as E19 in `plan/tools.md`.

## To merge

As of 2026-12-23, against main at f40c75bf9:

- `tools` (db64b3b7d): one conflict, in `examples/storage-demo/CMakeLists.txt`. Keep
  main's side, which already has the label that `tools` adds. `check.py build` without a
  target is refused now; `--all` builds the tree.

`speed` and `pi` are in. Left from them:

- `tools/check.py gate exfat`: on the PC it fails only because two cases skip, as
  `exfatprogs` is not installed there.
- `tools/readme_image.py measure` for `showcases/hello-web.md`, which the PC does not
  edit: it says 1,730,560 bytes for the x86-64 image, and the root README 1,686,016.

## Fixes in files the PC does not edit

- `tools/interop/h3spec.py` and `tools/interop/interop_runner.py` have a `#!` line and are
  not executable, which `check.py lint` refuses: `chmod +x` both.
- `.claude/`, with `tools`: four lines call `check.py build` without a target
  (`debug-network`'s `SKILL.md` 27 and 28, `vtr-worker.md` 82 and 328), and line 45 of
  `vtr-worker.md` is out of date. Old and new text are in section 7 of the self-review
  2026-12-23-tools-check-build. Section 7 of 2026-12-23-tools-mutate-selection has the new
  `--since` sentence for `.claude/rules/tests.md` and a rule for a closing mutation run.
- `CLAUDE.md`'s map does not name `bug-reports/`.
- `design/decisions/unnumbered-uprof-profiling.md` needs a number. Decision 0232 (USB mass
  storage) is proposed and waits for the owner.
- The dashboard's screenshot tests need one run with a Linux Chromium, which the PC lacks.

## Patches

The first six of `windows-pc-patches/` apply to main at f40c75bf9 as they are.
`h3-send-ring.patch` had a conflict in `platforms/web-host/README.md` and is rebased. With
the seven applied in order to b24fee319, `quic_connection_test` and `hello_web_h3_twin`
passed on linux-gcc; nothing else was run again. `web-no-traces.patch` can be dropped.

## Known gaps

- No test fails when QUIC or an image does not use the CPU's AES instructions, or when
  HTTP/3 has no send rings.
- `io::no_delay` does nothing, silently, on a stream that has no such option.
- The whole-repository review left findings that no phase places:
  `plan/reviews/2026-12-23-whole-repo/unplaced-findings.md`. The first (T7) is in QUIC and
  HTTP/3: no fuzz target reaches an open connection, though any client that finishes a
  handshake can send to one. Whether the first five go into the plan is asked of the owner
  and not answered yet.
