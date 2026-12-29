# Tools: L. Sessions, logs and waits

## L. Sessions, logs and waits

*3 done: [in full](../done/tools.md).*

- [ ] **L1.** A retained test-log summary taking preset and test names, or an artifact ZIP
  and testcase: provenance (the run and revision), assertion totals, skips, batch counts
  and time, the largest individual case, named-case status and time, bounded failure
  output and selected counters, from complete logs without rerunning; batch and individual
  timings apart; mutation batches with A15's per-entry provenance; captured before log
  rotation, never inferring totals from the remaining failure files. A
  tools/perf/ctest_times.py that sums and compares ctest logs is part of it. (From the
  ordinary interoperability peers self-review, 2026-12-19; also host HTTPS diagnostics,
  reason and native TLS record-adapter, 2026-12-19; F6/F10, 2026-12-13.)
- [ ] **L2.** `tools/sessions/stats.py --by-day`, and a count of rule-file loads, for 13h
  E2's "after" numbers. (From the workers' self-reviews, 2026-12-13.)
- [ ] **L3.** `tools/wait.py`: a log waiter that knows each tool's summary line (mutate,
  gate, test) and returns when it appears. (From the 12g (a) JSON self-review,
  2026-12-15.)
- [ ] **L4.** A script that searches session transcripts and saved logs for a console
  around a pattern. (From the console cut self-review, 2026-12-18.)

Done:

- [ ] **L5.** Filing a self-review's section 7 means grepping by hand whether each text
  is already in its target: a `lessons.py pending [SELF-REVIEW...]` that prints, per
  proposed text, the file and line where it is filed or "absent". (From the PC tools
  lessons self-review, 2026-12-23.)
