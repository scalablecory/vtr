# Self-review: the receive contract, part B, io_uring (0297 step 3)

2027-01-02, `plan/adhoc/phase-16-receiving.md`, branch `worktree-agent-a142e0c4361d45b54`;
part B at 0704537e2, its reader's three faults at 9f1889af3; written before the merge.

- **Process.** The table of waits had a row for who waits, none for what the others in the
  line want. Idle connections stood there and took the wake of one with data. No case of
  mine had an idle one beside a busy one while buffers were out.
- **Process.** I counted bytes held and not memory held: one byte kept a buffer. A bound
  on memory belongs in the shared suite from its first version, in bytes of buffers.
- **Rework.** The line went into `buffer_ring`, then out into a class of its own, because a
  program without it paid 448 bytes. The footprint diff before the tests would have said so.
- **Rework.** Four of 25 new mutation entries lived at first. One line was dead and is gone;
  two cases never reached what their names said (two readers on four buffers can't starve).
- **Rework.** A case of mine left a wait running past its outcome; gcc, clang and tsan
  passed it, asan did not. asan first for a test that ends with a wait out.
- **Recommendations.** agent: a table of waits has a row "what the others in line want".
  rule (tests): a case of scarcity asserts that nothing is left before it goes on.
