# Phase 5: HTTP/1.1

Goal: the HTTP library, transport-agnostic from the start.

Library: `http` (HTTP/1.1; server required for M1, client completed by phase 7). Depends
only on phases 1 and 2, so it can start on Linux over io_uring sockets before phase 4 is
finished.

- [x] Incremental parser tolerant of arbitrary segmentation, with a portable baseline. SIMD
      fast paths for x86-64 and AArch64 may land here or in phase 7.
- [ ] Connection and request model as concepts: the logical exchange, admission, streaming
      bodies, deadlines, cancellation. Pipelining and trailers may follow in phase 7.
      (Done except streaming bodies, carried into phase 6b: bodies must fit the connection
      buffer.)
- [ ] Zero-copy header and body access with explicit borrow, retain, detach and forward
      operations, and retention budgets that charge backing capacity. (Borrow only so far;
      the rest is carried into phase 6b.)
- [x] Limits on header size, field count, body size and connection resources; defenses
      against ambiguous framing and request smuggling; slow-peer handling.
- [x] Transport adapter concept, with adapters for the simulated byte stream, io_uring TCP
      sockets and the phase 4 TCP. No dependency on the project's executor, `uring` or TCP
      in the core.
- [x] Parser fuzzing; interoperability tests against independent clients over both
      transports.

Exit criteria: the server answers `curl` and a second independent client over io_uring
sockets and over the native stack on TAP; fuzz and smuggling suites pass; the HTTP core
links no TCP, `uring`, executor or platform code.
