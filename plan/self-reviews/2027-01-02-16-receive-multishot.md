# Self-review: one receive for many arrivals, RIO's pressure, half a TCP request

2027-01-02, `plan/adhoc/phase-16-receiving.md`, branch `worktree-agent-a142e0c4361d45b54`;
code at c75dcab7f, the reader's kernel fault repaired there; written before the merge.

- **Process.** I built on a new kernel feature and did not search for its known faults.
  The reader named CVE-2026-23473. One search belongs before such a feature's first line.
- **Rework.** The flow took over the path that four older mutation entries were killed on.
  I saw it only when they lived; their cases now run with the flow refused.
- **Rework.** "A sender in small pieces" failed 20 of 200. I suspected the small socket
  buffer, and a run refuted it: the sender waited 40 ms for a delayed acknowledgment.
- **Inefficiency.** A grep in the session's transcript filled my context with long lines.
- **Recommendations.** agent: a new kernel call comes with a search for its fixes and a
  trial by behavior. rule (tests): a new fast path names the entries whose path it takes.
