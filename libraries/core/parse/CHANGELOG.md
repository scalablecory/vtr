# Changelog: parse

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide (`USAGE.md`), and a kernel of its own with three programs in place of
  `lines.cpp`.
- Experimental: the kernel vocabulary (`parse::status`, `yield_now`, `available`, `peek`,
  `distance`, `span_of`, `find` over byte classes with SSE2 and NEON forms), the seam
  iterator with `run_segments`, `parse::testing::check_splits`, and
  `parse::testing::line_kernel`, a small kernel for tests, the example and the benchmark.
  The first protocol kernel is `http`'s request head (`vtr/http/request_parser.hpp`).
