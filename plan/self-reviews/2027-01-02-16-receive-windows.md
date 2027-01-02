# Self-review: the receive contract, part C, IOCP and RIO (0297 step 3)

2027-01-02, `plan/adhoc/phase-16-receiving.md`, branch `worktree-agent-a142e0c4361d45b54`;
part C at e93a864d8, its reader's seven findings at ef36c7c4f; written before the merge.

- **Process.** Part B's lesson was "memory, not bytes". I applied it to one stream's bound
  and not to who shares the pool: a stranger with one byte held a buffer on three systems.
- **Process.** The first question to Windows after a filled slot was asked after every
  slot: an upload took 25 us for 64 KiB and not 18. Only a run of old and new by turns
  showed it, and no test would have. It takes 21 to 22 now, which is in the plan.
- **Rework.** I wrote "expect: survives" with a reason that was false. Reading the callers
  again gave the case that kills it: who comes behind the line with a part.
- **Rework.** A newcomer's case for IOCP passed without the line's check, since a pass
  serves the line first. Only a buffer that comes back inside the pass reaches it.
- **Scripts.** The scratch counters of part B no longer compiled at this commit, since a
  type had changed. A count that is asked for twice belongs in the benchmark.
- **Recommendations.** agent: for a shared pool, the first case is as many silent peers as
  it has buffers. rule (tests): the reason of a survivor names the callers it looked at.
