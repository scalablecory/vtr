# Phase 7: Multicore and standalone releases (M2)

Goal: add scale, and finish the M1-path libraries as products in their own right.

Libraries: `topology` (hosted provider); multicore additions to `executor`, `sync` and
`allocators`; advanced `uring` features.

- [ ] `uring`: batching policy, multishot accept and receive, provided-buffer pools,
      registered buffers and zero-copy send, each capability-negotiated with correct
      fallbacks.
- [ ] One executor per core; bounded SPSC and MPSC cross-core queues; targeted wakeups.
- [ ] `topology`: hosted discovery of CPUs, caches and NUMA nodes, with a single-node
      fallback.
- [ ] Core-local allocator caches and batched remote-return of cross-core frees.
- [ ] HTTP: the client, and SIMD fast paths for AArch64 (x86-64 server-side fast paths,
      streaming bodies, trailers and retain/detach/forward land in phase 6b).
- [ ] `examples/hosted-http-client`, and a reverse-proxy example that forwards body chunks
      without copying.
- [ ] Release each M1-path library standalone (packages, versioned changelogs); they meet
      the release criteria from phase 6b, and the multicore additions must keep them met.
- [ ] Multicore stress tests; model checking of wakeup registration and the queues.
- [ ] Choose comparison systems and workloads, record baselines, and publish benchmarks
      against tuned alternatives with equivalent semantics.

Decisions to close: multicore scheduling; shared-state and reclamation policy; locality
policy (first cut); heap topology; benchmark commitments.

Exit criteria: M2 reached; the single-core and M1 profiles did not grow.
