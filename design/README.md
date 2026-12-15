# design

The project's own design documents.

- `architecture.md`: the draft architecture proposal, imported on 2026-12-06. Its opening
  table says which sections still govern and which a decision record or `PLAN.md`
  overrides.
- `decisions/`: architecture decision records ([index](decisions/README.md)). Where a
  record and `architecture.md` disagree, the record wins.
- `principles.md`: the governing principles; `pay-for-use.md`: how the pay-for-use
  principle is measured.
- `dependency-rules.md`: the dependency rules, whose checked form is
  `tools/check-deps/rules.json`.
- `requirements.md`: numbered requirements, each with how it is verified.
- `threat-model.md`
- `performance-targets.md`: investigation targets and, once baselines exist, budgets.
- `toolchains.md`: compilers, flags and QEMU invocations for the targets other than the
  host and x86-64 UEFI (AArch64, Cortex-M, RV32), and the network namespace lab by hand.
- `hardware/`: hardware profiles (the GPSDO and its HAT, the HAT's host protocol) and
  what the board validation image reports on each QEMU machine (`qemu-boards.md`).
- `templates/library-contract.md`: the sections a library README fills in.
- `streaming-filters.md` and `parametric-eq-profile.md`: proposals for the audio work
  (decision 0082); each opens with what of it is implemented.
- `txstore.md`: the transactional store's design (phase 12e), the owner's numbered
  decisions and Claude's; item 1's decision record settles it.
