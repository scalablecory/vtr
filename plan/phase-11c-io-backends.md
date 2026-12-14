# Phase 11c: More I/O backends

Split from phase 11b (the owner, 2026-12-13): 11b decides and lands the I/O model on the
backends that exist, and this phase adds backends under it. It follows phase 11, and it
is part of M5: its Windows items wait for the VM the owner provides, and are asked for.

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). The owner's
direction (2026-12-11):
- more backends are wanted: Linux epoll, Windows IOCP, Registered I/O and I/O rings;
- Windows is built with clang and the Microsoft ABI. It is tested in a Windows VM the
  owner provides (ask when that work starts), with Wine for development in between.

- [ ] A Linux epoll backend, passing the same contract suites, with a benchmark against
      `uring` on the same workload. It is the cheapest proof that the layers above are
      written once (GAP-31).
- [ ] The Windows toolchain: clang with the Microsoft ABI, the second standard library,
      Wine for development and the owner's VM as the authority. It needs a decision
      record. Then IOCP (GAP-32; moved here from phase 14).
- [ ] Registered I/O (GAP-33), then Windows I/O rings (GAP-34), starting with the probe
      in file 06, "a socket into a file".

Decisions to close: the Windows toolchain.

Exit criteria: every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged on
`uring`, epoll, IOCP and the native stack, and passes one contract suite on each.
