# Brief: usage for every library (phase 12l), on the Windows PC

For the Claude Code session on the owner's Windows PC, beside its other briefs
([windows-pc.md](windows-pc.md), [windows-pc-tools.md](windows-pc-tools.md)). Read this
file first, then `CLAUDE.md`, `INTENT.md`,
[plan/phase-12l-usage.md](../phase-12l-usage.md) in full,
[plan/phase-12m-apis-from-examples.md](../phase-12m-apis-from-examples.md),
`.claude/rules/readme.md` and `plan/rules.md`'s "Usage stays the best showcase".

The owner's words (2026-12-23), in the order given:
- "i want to setup a new phase that will, for every library in vtr, add usage
  documentation, examples, etc. for how it should be used in real-world. as part of this
  exercise, the goal is that the usage has beautiful exciting UX with a confident
  flexibility and feature set. in reality, most of our libraries will not measure up to
  "shippable" status and likely exist closer to "informed demo" in many cases. for the
  ones where that isn't the case, we should put them into a new phase for improving the
  APIs itself from the perspetive of a shippable highly concise and understandable
  example."
- "the usage examples would be kept up-to-date as code changes, too, always representing
  the best showcase of the individual library."
- "the codebase is huge, so it must be very systematic with processes to ensure every
  library is touched properly. also, this be an opportunity to make the README for reach
  library ensure it is up to date, consistent with other library README in structure,
  and so on. i don't want you to do this work -- i just want it in the plan, for the
  windows PC to execute."

## The task

Phase 12l, in its order: batch 0 (the machinery, with the "Kept current" check, the
phase's last item) first, then batches 1 to 15. The scope is every component under
`libraries/` and `hal/`; `platforms/` and `examples/` are not in it. 12l is the PC's next
work once its open batches on `hyperv`, `pi` and `tools` close; under the one-build-worker
rule its M9 work continues as capacity allows. What each component gets, the rubric, the
steps every component passes and when a batch closes are in the phase file; this brief
does not restate them. Phase 12m is not this brief's: open its items, one per component
graded informed demo, and build none of them.

## How the PC runs it

- **One branch, `usage`.** The PC's lead plans and merges its workers into it, as with
  `hyperv`, `pi` and `tools`; the Linux lead merges `usage` into main. Push it after each
  batch closes, with an entry in `plan/briefs/windows-pc-notes.md` saying which batch
  closed, what `usage.py status --batch N` shows, the grades, and the 12m items opened.
- **Batches as the phase file says,** one worker per batch, and its gates, mutations,
  intent review and self-review once per batch (the owner, 2026-12-21). The pilots of
  batch 1 come back to the PC's lead before the rest of batch 1 starts; the template, the
  skill and the rubric's wording are revised then, once.
- **Claim before a batch.** List the batch's components in the notes file under the
  batch's heading. A component a Linux batch is changing goes to the end of its batch or
  a later one, and the notes say which (during M5, hello-web's path: `http`, `http2`,
  `http3`, `qpack`, `quic`, `web`, `ntp`, `tls`, the web hosts). Merge main into `usage`
  before each batch and again before each push.
- **What a batch may change:** `USAGE.md`, `README.md`, `CHANGELOG.md`, `tests/README.md`,
  `examples/` and the CMake that registers the examples and their tests, in the batch's
  components; `tools/check-release/ratchet.json` entries of those components (removed,
  never added); the phase files 12l and 12m. Not a public header, a source file or a test
  of the library: a friction is recorded in the grade, not fixed (12m fixes it), and a
  README-check finding that only code can fix (`config-valid`) is a 12m item, not an edit.
  Batch 0 changes tools (tools/usage/, new; `check_release.py`), the skills and their
  tests.
  A README claim found false where the code is wrong is a defect: an open item in the
  component's phase, not an edit to the code.
- **Where it runs:** the examples and their tests build and run on linux-gcc under WSL as
  every other test does; an example that needs a QEMU image or hardware the PC does not
  have is listed in the notes for the Linux lead to run, and its step stays open until it
  has.
- **Decide, don't wait** (the owner, 2026-12-23: "go autonomously"): a question the phase
  file does not answer is the PC's lead's to decide and record, with the alternative, in
  the batch's notes entry.

## Done

Phase 12l's "Reached when", on main after the last merge: `tools/usage/usage.py status`
shows every component under `libraries/` and `hal/` done and none unassigned, and the
"Kept current" check is in force in `check_release.py`.
