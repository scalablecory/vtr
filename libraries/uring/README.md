# uring

Status: not started (core operations in Phase 2, on the M1 path; advanced features in Phase 7).

Native C++ implementation of Linux io_uring (no liburing dependency) with safe operation APIs
over the `async-io` contracts. Multishot operations, provided buffers, registered buffers and
zero-copy paths are capability-negotiated with correct fallbacks.

Usable without `executor`.
