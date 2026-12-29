# Phase 11c: More I/O backends: Linux epoll

Linux's epoll under the I/O model that `uring`, IOCP and the native stack already carry. The
owner's direction (2026-12-11): more backends are wanted: Linux epoll, Windows IOCP,
Registered I/O and I/O rings. The three of Windows are in [phase 22](phase-22-windows.md);
the gap review is `plan/reviews/2026-12-11-gaps/`, files 03 to 08.

**Reached when** every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged on
`uring`, epoll and the native stack, and passes one contract suite on each.

## Items

- [ ] A Linux epoll backend, passing the same contract suites, with a benchmark against
      `uring` on the same workload. It is the cheapest proof that the layers above are
      written once (GAP-31).
