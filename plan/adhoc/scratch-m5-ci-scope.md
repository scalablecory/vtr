# Scratch: M5 validation scheduling

2026-12-20; base e2d93c43; worker branch codex/m5-ci-scope.

- Inspected CI selection, per-test fingerprints and result ledgers, hosted test
  registrations, wrapper selection interfaces, usage and their recent history.
- Existing --only selects stages, not individual invocations. Existing wrappers
  cannot combine partition selection with the authorized individual deferrals.
- Propose explicit M5 scope, preserving full definitions and ordinary cases through
  separately named scoped variants. Report each deferred invocation as not run.
  Include scope in selection, ledger and evidence identity; reject unknown scope.
- Verify selection and accounting with fixture-only unit tests and listing checks;
  never execute held invocations or full tiers. Run affected lint, meaningful
  mutations, release/docs checks and deps after implementation authorization.
- Await lead implementation handoff. No phase files or generated PLAN changed yet.
