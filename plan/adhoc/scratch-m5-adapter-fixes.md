# Adapter lifecycle repair

Scope: phase11b PRV-01 terminal shutdown ownership and PRV-04 pending read guard.
Keep main's local-token contract and borrowed write lifetime requirements.

1. Trace contracts and callers; reproduce pending unawaited read and delayed close.
2. Repair the local read guard, retaining completed-unawaited behavior; prove pending,
   readiness, cancellation and resumed controls on both compilers and ASan.
3. Propose shutdown lifetime/error state and selected/unselected cost to the lead
   before shared storage or public API changes. Implement the agreed bounded design.
4. Run named plans before selections, affected mutation proofs, component gate,
   release/lint and consumer checks; record actual costs and remaining gaps.

Initial source/size preflight passes for both adapter headers and adapter tests.
No build has run; inspect named plans for cold scope before launching.
