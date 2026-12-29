# Linux lead handover: 12i batch 1 and the released claims (2026-12-28)

The Linux lead session of 2026-12-28 closed permanently. Its open claims in
`plan/claims.md` were released for the next session's claims; this file keeps the state
it handed over.

## 12i batch 1 and its worker

- Batch 1 (items 1, 2 and part of 3) is merged and pushed; 12i stays open at item 3's
  remaining sub-items (B1.4's fallbacks and 405, B1.5's events captures, the body-rule
  cost share), the owner's answer to question 2, and the rest of the phase (B2, A1 to
  A3, the guide). Decision 0286 is proposed until the owner accepts it.
- Worker `af06a036451588376` (worktree agent-af06a036451588376 on the Linux lead's
  computer, branch `worktree-agent-af06a036451588376`) built batch 1 and was paused; that
  session is closed, so it cannot be resumed. Its branch tip ab18566c0 is main's history
  (e653862f3 plus the self-review merged in 488a440a1) and holds nothing unmerged; its
  worktree's `build/` (2.1 GB) holds its `brief.md` and check logs. Remove both when
  wanted (`git worktree remove` and `git branch -d`), or reuse the worktree for batch 2
  after fast-forwarding it to main.
- Its self-review is `plan/self-reviews/2026-12-28-12i-batch1.md`, its lessons are
  filed in 488a440a1, and the two `hello_inlined_linux` expected survivors under
  linux-clang are named in `plan/phase-12i-application-framework.md`.

## Threads left in the released claims

The last tree with the Linux lead's open claims is d118f7cd9; its `plan/claims.md` has
every thread under them, the PC lead's included. Still open among them:

- the PC lead's question (2026-12-25) on the Hyper-V images' busy meter: may the PC
  time `run_loop` and `found_nic`'s loops with `platforms/web-host/hyperv/` and the
  lines of `uefi.hpp` it needs?
- the PC lead's report and question (2026-12-26, again 2026-12-28): the `tls-stream`
  out-of-memory defect (`plan/reviews/2026-12-26-tls-stream-out-of-memory.md`, TSM-1),
  with a 15-line patch ready: will the Linux lead apply it, or may the PC?
- the PC lead's question (2026-12-26): "Handlers as types" in
  `plan/phase-12m-apis-from-examples.md` in `libraries/net/web` and
  `examples/hello-web/hello.cpp`: does the Linux lead build it, or may the PC?
- the PC lead's reports (2026-12-24) of `hello_web_footprint_event_log` and
  `hello_web_trace_names_size` failing on kvm-x86_64, the linux-aarch64 TLS script
  failures, and `hello_web_qemu_dns6_late`'s flake.
- the PC lead's request (2026-12-27) for a log per stage in `tools/ci/run.py`.
