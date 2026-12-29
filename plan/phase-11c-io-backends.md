# Phase 11c: More I/O backends: Linux epoll

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Split from phase 11b (the owner, 2026-12-13): 11b decides and lands the I/O model on the
backends that exist, and this phase adds backends under it. It follows phase 11 and 11b.
On 2026-12-17, when the phases were aligned with the milestones, its Windows items (the
toolchain, IOCP, Registered I/O and I/O rings) moved to 13g, since M9 is Hyper-V and
Windows together; epoll, which no milestone names, is M18's.

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). The owner's
direction (2026-12-11): more backends are wanted: Linux epoll, Windows IOCP, Registered
I/O and I/O rings.

- [ ] A Linux epoll backend, passing the same contract suites, with a benchmark against
      `uring` on the same workload. It is the cheapest proof that the layers above are
      written once (GAP-31).

Exit criteria: every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged on
`uring`, epoll and the native stack, and passes one contract suite on each.
