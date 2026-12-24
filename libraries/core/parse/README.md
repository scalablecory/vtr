# parse

Status: experimental (0.1.0).

Names: target `vtr::parse`, include `<vtr/parse/...>`, namespace `vtr::parse`.

Parsing over a sequence of buffers with a parser written once: a kernel is a synchronous
function template over an iterator, run over pointers into one buffer for speed and, for
the few bytes of a decision that straddle two buffers, over a seam iterator that crosses
them. It holds no stream, no coroutine and no buffer type, and no protocol: the kernels
are their protocols' (`http`'s request head). [USAGE.md](USAGE.md) shows it in use.

- A kernel's vocabulary: `status`, `yield_now`, `available`, `peek`, `distance`,
  `span_of`, and `find` over byte classes (SSE2 or NEON blocks over pointers).
- The seam iterator, and `run_segments`, the wrapper that runs a kernel over a list of
  buffers: pointers in each, the seam iterator only for a decision across a seam.
- `feeder`: a kernel fed one piece at a time, for a read buffer that is used again.
- `testing::check_splits`: a kernel's result over every two-way (and three-way) split of
  an input, compared with the whole input's.
- `testing::line_kernel`: a small kernel (CR LF lines) for tests, examples and benchmarks.

API: `vtr/parse/kernel.hpp` (`status`, `find`), `vtr/parse/seam.hpp` (`seam_iterator`,
`run_segments`), `vtr/parse/feeder.hpp` (`feeder`), `vtr/parse/testing/check_splits.hpp`,
`vtr/parse/testing/lines.hpp`.

```cpp
const std::span<const char> buffers[] = {first, second}; // cut anywhere
vtr::parse::testing::line_kernel kernel;                  // any kernel: run(It&, End, Sink&)
vtr::parse::testing::line_counter sink;
vtr::parse::position at;
const vtr::parse::status s = vtr::parse::run_segments(kernel, buffers, sink, at);
```

Examples: `examples/mail_text.hpp`, a kernel for the text of a mail as SMTP sends it, run
over three pieces (`examples/parse_first.cpp`), over reads into one buffer
(`examples/parse_stream.cpp`) and over every cut (`examples/parse_check.cpp`).

Untrusted input: where a peer cuts its bytes, fuzzed by `parse_seam_fuzz`.
Footprint gate: `parse_footprint`.

## Files
- `include/vtr/parse/kernel.hpp`: the kernel contract, the pointer helpers, the byte
  classes and `find`.
- `include/vtr/parse/seam.hpp`: `seam_iterator`, its helpers, `position` and
  `run_segments`.
- `include/vtr/parse/feeder.hpp`: `feeder`.
- `include/vtr/parse/testing/check_splits.hpp`: `check_splits`.
- `include/vtr/parse/testing/lines.hpp`: `line_kernel` and `line_counter`.

## Ownership, cancellation, allocation

Nothing here holds a buffer or allocates (`check_splits`, a test helper, copies each part
of its input to the heap). A `feeder` copies the undecided bytes, fewer than its
`Lookahead`, into itself. A kernel's sink gets views into the caller's buffers
(`span_of`), valid as long as those buffers are; a sink that keeps a token cut by a seam
copies it (`http`'s request builder copies into the request's arena). Through a `feeder` a
view may lie in the feeder: valid until the sink returns. Nothing suspends; there is
nothing to cancel.

### Errors

Nothing throws (every call is `noexcept` but `run_segments` and `feeder::feed`, which pass
on what a kernel or its sink throws, and `check_splits`, which passes on `std::bad_alloc`
and what its callable throws). After such a throw, as after a refusal, a `feeder` answers
`failed` to every call. One whose kernel leaves its whole `Lookahead` undecided panics. A
kernel that asks `span_of` for a span across a seam is broken, and panics. No lookahead
leads there, however the input is cut, for a kernel that keeps the two rules of
`kernel.hpp`: it checks `yield_now` before every decision, and hands over what a scan
passed before it returns `need_more`. One that holds a token back until its end arrives
breaks the second; `check_splits` finds it.

## Limits and frames

No limits of its own: a kernel's lookahead is its own (`available`). A lookahead of n
costs at most n - 1 short runs over the seam iterator at each seam. No coroutine frames.

## Known hazards

- A kernel's views from a split input point into every buffer the input touched: a stream
  that recycles a buffer once its bytes are consumed must hold them while the views are
  used. `run_segments` does not hold them.

## Not supported

- The copy-and-recall and carry-into-headroom seam strategies: the seam iterator only.
- Vector scans that read into slop past a buffer's end: every scan stops at `end`.
- Kernels for HTTP/2 frame headers and QUIC integers.

## Verification

- `parse_seam_test` (8 cases): the vector scans against the byte loop at every length and
  offset, the byte classes, the seam iterator, the panic of a span across a seam, a small
  kernel's seam runs (only the undecided bytes), `run_segments`' stopping points, and
  `check_splits` on a kernel that agrees and on one that does not.
- `parse_cuts_test` (6 cases): a kernel that looks four bytes ahead, at every two cuts,
  one byte in each buffer with empty ones between, buffers one at a time, and its seam
  runs.
- `parse_feeder_test` (6 cases): messages in pieces of every size, one that ends inside
  the bytes kept, every two cuts, refusals, a sink that throws, and the panic of a kernel
  that leaves too much.
- `parse_seam_fuzz`: that kernel against its rule over the whole text, cut by the input,
  through `run_segments` and through a `feeder`.
- `parse_first_runs`, `parse_stream_runs` and `parse_check_runs`: what the examples print.
- The HTTP/1.1 request kernel's tests and fuzz target (`http_request_parser_fuzz`) are
  `http`'s.
- Mutations: `tests/mutations.json`.

## Benchmarks

`parse_bench`: the line kernel over 4 KiB of 64-byte lines whole and cut at a moving
offset, and the field-value scan alone. The request head kernel's numbers are `http`'s
(`http_bench`). Recorded 2026-12-18, Intel Core i7-4810MQ, linux-clang (clang 20,
optimized); instructions from `tools/perf/insn.py` (callgrind, 2,000 iterations), wall
time the median of 5 under the measurement lock at a 1-minute load of 0.88:

| Case | instructions | ns |
|---|---|---|
| CR LF lines, 4 KiB whole | 20,941.8 | 2,846.6 |
| CR LF lines, 4 KiB split at a moving offset | 21,843.1 | 2,903.4 |
| find a field value's end, 4 KiB (SSE2) | 4,106.7 | 336.0 |

The line kernel scans for CR a byte at a time (its byte class has no vector form): it is
a test kernel, not a fast one.
