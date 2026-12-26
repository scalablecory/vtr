# parse

Status: experimental (0.1.0). Decision 0253 (items 9 to 13, `step`).

Names: target `vtr::parse`, include `<vtr/parse/...>`, namespace `vtr::parse`.

Parsing over a sequence of buffers with a parser written once. A parser decides one thing
in each call of its `step`; the library runs it over the pieces where they lie, joins the
few bytes of a decision that a cut goes through, and tells it when the input ends. It
holds no stream, no coroutine and no buffer type, and no protocol: the parsers are their
protocols'. [USAGE.md](USAGE.md) shows it in use.

- A parser with `step` and `finish`: `run` over a whole text or a list of pieces,
  `feeder` for a read buffer that is used again. A broken rule is a panic that names it.
- `cursor`: what `step` sees: `has`, `text[i]`, `skip`, `until`, `up_to`, `ended`.
- Kinds of bytes: `any_of<'\r', '\n'>`, `not_digit`, compared sixteen at a time; `word<N>`
  puts a short word together across cuts.
- `testing::check_parser`: a parser's result at every cut and every end of a text,
  compared with the uncut text's.
- The other way, for a parser that counts instructions: a kernel, one `run` over an
  iterator, compiled for pointers and for a seam iterator that crosses the cuts
  (`run_segments`, `feeder`, `testing::check_splits`). `http`'s request head is one.

API: `vtr/parse/step.hpp` (`decision`, `cursor`, `run`), `vtr/parse/feeder.hpp`
(`feeder`), `vtr/parse/kinds.hpp` (`any_of`, `not_digit`), `vtr/parse/word.hpp` (`word`),
`vtr/parse/testing/check_parser.hpp`; for kernels `vtr/parse/kernel.hpp` (`status`,
`find`), `vtr/parse/seam.hpp` (`seam_iterator`, `run_segments`),
`vtr/parse/testing/check_splits.hpp`, `vtr/parse/testing/lines.hpp`.

```cpp
const std::span<const char> pieces[] = {first, second};              // cut anywhere
if (vtr::parse::run(mail_text{}, pieces, print) != vtr::parse::status::done)
  std::puts("(the rest of the mail is missing)");

vtr::parse::feeder<mail_text> feeder;                                // or read after read
while (feeder.feed(piece, print) == vtr::parse::status::done)
  std::puts("one mail");
```

Examples: `examples/mail_text.hpp`, a parser for the text of a mail as SMTP sends it, run
over standard input as it comes (`examples/parse_first.cpp`), over one mail after another,
each answered (`examples/parse_stream.cpp`), and over every cut
(`examples/parse_check.cpp`); and lines of a name and a value
(`examples/parse_settings.cpp`).

Untrusted input: where a peer cuts its bytes, fuzzed by `parse_seam_fuzz`.
Footprint gate: `parse_footprint`.

## Files

- `include/vtr/parse/step.hpp`: `decision`, `cursor`, `run`, and what runs every parser
  with a `step`.
- `include/vtr/parse/feeder.hpp`: `feeder`, for such a parser and for a kernel.
- `include/vtr/parse/kinds.hpp`: `any_of` and `not_digit`.
- `include/vtr/parse/word.hpp`: `word`.
- `include/vtr/parse/position.hpp`: `position`, a place in a list of pieces.
- `include/vtr/parse/kernel.hpp`: the kernel contract, the pointer helpers, the byte
  classes and `find`.
- `include/vtr/parse/seam.hpp`: `seam_iterator`, its helpers and `run_segments`.
- `include/vtr/parse/testing/check_parser.hpp`: `check_parser`.
- `include/vtr/parse/testing/check_splits.hpp`: `check_splits`.
- `include/vtr/parse/testing/lines.hpp`: `line_kernel` and `line_counter`.

## Ownership, cancellation, allocation

Nothing here holds a buffer or allocates (`check_parser` and `check_splits`, test helpers,
copy each part of their input to the heap). A `feeder` copies the undecided bytes, fewer
than the parser's `lookahead`, into itself. A sink gets views into the caller's buffers,
valid as long as those buffers are; a sink that keeps a token cut by a seam copies it
(`word`, or `http`'s request builder, which copies into the request's arena). Through a
`feeder` a view may lie in the feeder: valid until the sink returns. Nothing suspends;
there is nothing to cancel.

### Errors

Nothing throws of itself: `run`, `run_segments` and a `feeder`'s calls pass on what a
parser or its sink throws, and the test helpers `std::bad_alloc` too. After such a throw,
as after a refusal or an input that ended too early, a `feeder` answers `failed` to every
call. A refusal is a value, `status::failed`: a peer can send one with every message.

A parser with a `step` that breaks a rule (`cursor`'s and `decision`'s comments) panics
with the rule's name, whatever the cuts, but for one: a `step` that hands something out
and then returns `need_more` does so twice, which `check_parser` finds. A `feeder` whose
message ends without a byte panics too: it would end for ever.

A kernel that asks `span_of` for a span across a seam is broken, and panics; so does the
`feeder` of one that leaves its whole `Lookahead` undecided. No lookahead leads to the
first, however the input is cut, for a kernel that keeps the two rules of `kernel.hpp`: it
checks `yield_now` before every decision, and hands over what a scan passed before it
returns `need_more`. One that holds a token back until its end arrives breaks the second;
`check_splits` finds it.

## Limits and frames

No limits of its own: a parser's `lookahead` is its own, and that many bytes of stack are
joined at a cut. A lookahead of n costs at most n - 1 decisions over joined bytes at each
cut. A `word<N>` holds N characters. No coroutine frames.

## Known hazards

- A parser's views from a split input point into every buffer the input touched: a stream
  that recycles a buffer once its bytes are consumed must hold them while the views are
  used. `run` and `run_segments` do not hold them.
- **A `feeder` that is never told of the end.** A program that does not call `finish()`
  when its input closes loses a message that was cut off, and a last one that only the end
  completes, without a word. The library cannot see it.

## Not supported

- The copy-and-recall and carry-into-headroom seam strategies.
- Vector scans that read into slop past a buffer's end: every scan stops at the end.
- Parsers for HTTP/2 frame headers and QUIC integers.
- Going back: a `step` takes bytes for good. What needs more than a few bytes ahead keeps
  what it saw in its members.

## Verification

- `parse_step_test` (19 cases): the parser of `fuzz/code_parser.hpp` against its rule at
  every two cuts of each short text; parts lie in the caller's pieces; the end of the
  input, by `run` and by a `feeder`; each rule's panic; `word`; and `check_parser` on
  parsers that agree and on three that do not.
- `parse_step_refused_0` to `parse_step_refused_4`: a parser without `finish`, or with
  another mistake in its declarations, does not compile and is told why.
- `parse_seam_test` (8 cases), `parse_cuts_test` (6) and `parse_feeder_test` (6), for
  kernels: the vector scans against the byte loop, the seam iterator and `run_segments`, a
  kernel that looks four bytes ahead at every two cuts, and the feeder's messages,
  refusals, throws and panic.
- `parse_seam_fuzz`: that kernel and that parser against their rule over the whole text,
  cut by the input, as a list and through a `feeder`.
- `parse_first_runs`, `parse_stream_runs` and `parse_check_runs`: what the examples print.
- Mutations: `tests/mutations.json`.

## Benchmarks

`parse_bench`: a mail of 4 KiB by `examples/mail_text.hpp` and by a loop with a state for
each byte; the line kernel over 4 KiB of 64-byte lines; both also cut at a moving offset;
and the field-value scan alone. 2026-12-25, AMD Ryzen 9 5950X under WSL2, linux-clang
(clang 20, optimized), not pinned, under the measurement lock at a 1-minute load of 0.94
to 1.14, `tools/bench/collect.py --runs 5`:

| Case | ns |
|---|---|
| a mail by steps, whole | 1,104.9 |
| a mail by steps, split at a moving offset | 1,132.0 |
| a mail by a loop with a state for each byte | 5,867.1 |
| CR LF lines, 4 KiB whole | 1,173.5 |
| CR LF lines, 4 KiB split at a moving offset | 989.1 |
| find a field value's end, 4 KiB (SSE2) | 133.2 |

With GCC 14 the mail took 622 ns by steps, 647 split and 2,189 by the loop, in one run with
other work on the machine (2026-12-25), so these three only indicate.

Instructions of the kernels (`tools/perf/insn.py`, linux-clang, 2,000 iterations,
2026-12-18): 20,941.8 for the lines whole, 21,843.1 split, 4,106.7 for the scan.

The line kernel scans for CR a byte at a time (its byte class has no vector form): it is
a test kernel, not a fast one.

**When a kernel is worth its rules:** `http`'s request head, many short tokens, was
written once with a `step` too, over the same builder and without its error reports
(2026-12-25, a copy that is not kept). A browser's request took 9,013 instructions with
Clang and 9,924 with GCC, against the kernel's 5,714 and 5,983; split in two, 9,353 and
10,266 against 6,054 and 6,328.
