# buffer

Status: not started (Phase 1).

Zero-copy buffer primitives shared by every I/O library: exclusively owned buffers and pool
leases, borrowed views, retained immutable slices, core-local and cross-core shared buffers,
segmented chains with cursors, and scatter/gather vectors.

Constraints: freestanding-compatible, no mandatory allocation, no mandatory atomic reference
counting, no dependency on any other library in this repository.
