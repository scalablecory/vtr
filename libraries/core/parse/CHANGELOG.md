# Changelog: parse

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide (`USAGE.md`), and a kernel of its own with three programs in place of
  `lines.cpp`.
- `feeder` (`feeder.hpp`): a kernel fed one read after another from a buffer that is used
  again. It keeps fewer bytes than the kernel looks ahead, whatever a peer sends, stops at
  each message's end so that all messages of one read are found, and reads nothing after a
  refusal.
- Fixed: a kernel that looks more than two bytes ahead ended the program at some cuts of
  its input. The seam iterator went on after a decision that left it in front of the seam,
  the next scan crossed the seam, and `span_of` refused. `yield_now` is true now as soon as
  the seam iterator has moved, so pointers take over in the same buffer. A lookahead of two
  is unchanged. Removed: `seam_iterator::crossed`, which nothing used but `yield_now`.
- Experimental: the kernel vocabulary (`parse::status`, `yield_now`, `available`, `peek`,
  `distance`, `span_of`, `find` over byte classes with SSE2 and NEON forms), the seam
  iterator with `run_segments`, `parse::testing::check_splits`, and
  `parse::testing::line_kernel`, a small kernel for tests, the example and the benchmark.
  The first protocol kernel is `http`'s request head (`vtr/http/request_parser.hpp`).
