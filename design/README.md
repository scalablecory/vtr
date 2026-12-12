# design

The project's own design documents. Planned contents, all produced in Phase 0:

- `architecture.md`: the architecture, imported from the December 2026 draft proposal and
  maintained here from then on.
- `principles.md`: the governing principles, including the pay-for-use rules.
- `requirements.md`: requirements, each traceable to research records where applicable.
- `threat-model.md`
- `performance-targets.md`: investigation targets and, once baselines exist, budgets.
- `decisions/`: architecture decision records.
- `toolchains.md`: compilers, flags and QEMU invocations for the targets other than the
  host and x86-64 UEFI (AArch64, Cortex-M, RV32), and the network namespace lab by hand.

The draft proposal is not final. Where it and a decision record disagree, the decision record
wins and the architecture document is updated to match.
