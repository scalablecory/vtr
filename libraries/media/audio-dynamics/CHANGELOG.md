# Changelog

## 0.1.0 — 2026-12-12

- Default zero-amount tracking keeps filter/detector histories warm with exact
  dry output; explicit freeze remains available. Add readiness, rate/effective
  configuration equivalence and rights-aware storage queries for transitions.

- API-reviewed follow-through: split control/preparation/workspace/processor
  headers, named workspace binding, separate cold link geometry and noncopyable
  processors. Experimental bind callers must migrate to the new typed views.
- Independent sustain/relief timing and finite live amount/punch target ramps;
  reset restores initial current/target controls. No allocation or lookahead.

Experimental reusable component for caller-backed bass dynamics. No heap or I/O.
