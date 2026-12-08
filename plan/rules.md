# Rules that apply to every phase

A phase is done when its exit criteria hold, not when its code exists. For every library a
phase delivers:

- It builds, tests and benchmarks on its own, outside the full tree.
- It has a documented public API, an ownership and cancellation contract, and a standalone
  example.
- Its dependencies obey the dependency rules: no platform imports in portable code, no cycles,
  nothing unrelated pulled into a minimal consumer.
- It has a pay-for-use contract and tests for it: minimal-profile binary footprint, `sizeof`
  and alignment of hot types, allocation counts, and inactive-feature cost.
- Hosted builds pass under ASan and UBSan, and TSan where threads are involved. Parsers and
  untrusted-input paths are fuzzed.
- Freestanding-capable libraries build without exceptions, RTTI, a general-purpose heap or OS
  threads.
- An I/O abstraction (stream, datagram, packet device, clock, memory provider) is not
  considered settled until it has a Linux implementation, a no-OS implementation and a
  simulated one, all passing the same contract test suite. An abstraction with one
  implementation is a guess.
- Every decision it forced is recorded under `design/decisions/`.

Releases before a library meets the full independent release criteria are labeled
experimental; one that meets them for its milestone's scope is labeled preview (decision
0003). Libraries on the M1 path were built to a correct, tested subset first; phase
6b (M1b) finishes them to these rules for the M1 scope, and phase 9 and later extend that
scope. A phase is not marked done while any of these rules is unmet for a library it
delivers; an exception needs the owner's approval and is recorded in the status table.
