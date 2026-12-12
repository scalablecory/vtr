# Gap review: parsing over a sequence of buffers

Part of the [gap review of 2026-12-11](README.md).

The stream contract ([06-streams.md](06-streams.md)) returns buffers of the stream's
choosing, so every parser above a stream meets a sequence of buffers. The owner
(2026-12-11): "It is really challenging to build high-performance parsing over a
sequence of buffers ... i think with templates and some helper types, we could allow
one to write a parser once and adapt it, as good as hand-written code." And: "the I/O
API needs to be able to pass data around efficiently. the layer above it needs to be
able to parse that data efficiently, and the layer above that needs to be able to use
the parse data efficiently."

This file is the design the discussion arrived at. Most of its shape is the owner's;
the attributions are in "Where the design came from".

Status: a design. Two scratch probes showed the mechanism is correct; nothing about
speed has been measured, and no record has been written for it.

## Contents

- [The design in brief](#the-design-in-brief)
- [Terms](#terms)
- [What others do](#what-others-do)
- [Lessons from System.IO.Pipelines](#lessons-from-systemiopipelines)
- [The kernel](#the-kernel)
- [Seams](#seams)
- [The wrapper and its strategies](#the-wrapper-and-its-strategies)
- [Whole tokens and pieces](#whole-tokens-and-pieces)
- [Using the parsed data](#using-the-parsed-data)
- [Worked example: CRLF CRLF](#worked-example-crlf-crlf)
- [What the probes showed](#what-the-probes-showed)
- [Considered and not chosen](#considered-and-not-chosen)
- [Hazards and limits](#hazards-and-limits)
- [To verify](#to-verify)
- [Where the design came from](#where-the-design-came-from)
- [Sources](#sources)

## The design in brief

1. **A parser is written once, as a kernel**: a synchronous function template over an
   iterator type, with the position in the grammar in a small state enum. It hands
   tokens to a sink.
2. **The fast instantiation is over raw pointers** into one buffer, with vector
   scans. It runs on from token to token until the input ends. This is the
   hand-written contiguous parser.
3. **At the end of a buffer the kernel pauses**, having handed over every byte it
   could decide. What it leaves is shorter than the grammar's lookahead: usually
   nothing, sometimes the first bytes of a possible delimiter.
4. **A wrapper deals with the seam**, and how is its choice: call the same kernel
   with a slow, seam-aware iterator that leaves as soon as it is past the seam; or
   copy to a sequential buffer and call the pointer instantiation again; or keep the
   data sequential in the first place so that seams hardly occur.
5. **No public API has a sequence type.** Kernels see an iterator pair, sinks see
   spans, and the layer above gets spans.

## Terms

- **Atom**: a token the kernel returns (the owner's term): a field name, a field
  value, the end of the head.
- **Piece**: part of a token, when a token is delivered in more than one span.
- **Lookahead**: the most bytes the grammar must see at once to decide what comes
  next. HTTP/1.1: 4 (CRLF CRLF; in practice CRLF and one byte, to tell an obsolete
  fold from a new line). An HTTP/2 frame header: 9. A QUIC integer: 8. A TLS record
  header: 5.
- **Seam**: the boundary between two buffers that are not adjacent in memory.
- **Slop**: bytes readable past the end of a buffer's data (stale contents, never
  input), which let vector code load whole blocks without a careful tail.

## What others do

| Approach | Examples | Result |
|---|---|---|
| A cursor that hides the segments | .NET `SequenceReader`, Rust `bytes::Buf`, segmented iterators | Every access checks for a segment end, and vector scans cannot cross one. One public experiment (parsecore, a CSV parser) measured 2.2 s on a span against 16.8 s on a sequence and 19.0 s with the reader |
| Two code paths, written by hand | Kestrel's HTTP parser: a span path and `TryParseMultiSpanHeader` | Fast, and the parser is written twice. Microsoft's guidance for sequences is exactly this |
| A state machine resumable at any byte | llhttp, Ragel-generated parsers (m) | Takes any segmentation; state per byte, tokens in pieces, needs a generator |
| Restart on incomplete | picohttpparser, httparse, winnow's partial mode | Plain code over contiguous bytes that can answer "incomplete"; the caller accumulates and runs it again. picohttpparser resumes only its search for the end of the head (`last_len`); winnow's guide warns that it re-parses from the start |
| Slop bytes and a patch buffer | protobuf's and upb's `EpsCopyInputStream` | The parser always sees contiguous memory with 16 readable bytes past its limit. At a chunk end a few bytes are copied into a 32-byte patch buffer and parsing continues there |
| Pull-up | BSD `m_pullup(m, len)` | Makes the first `len` bytes of a buffer chain contiguous by copying forward; a small ceiling on `len`, and a known tendency to copy when it did not have to |
| Copy the partial line to a new buffer | nginx's large header buffers | Works, and every pointer taken into the old buffer must be rebased; nginx's history shows that going wrong more than once |
| Consumed and examined | .NET pipelines' `AdvanceTo` | The reader says what it finished and how far it looked; the second prevents rescanning and spurious wakeups |
| Adjacent receives | io_uring incremental buffer rings (kernel 6.12) | The next receive continues in the same buffer behind the last, so successive reads are contiguous in memory |

(m): from memory, not from a source read for this review.

## Lessons from System.IO.Pipelines

The owner (2026-12-11): pipelines are "pretty well aligned with the more modern uring
type I/O" but "very challenging to use efficiently. It is simple to use a simple
sequential buffer to read into, and you can get very excellent performance.
Extracting perf out of the Sequence is maybe possible but very hard."

**What works, and is kept**

| Pipelines | Here |
|---|---|
| The transport, not the consumer, chooses and pools receive memory | `read()` returns the stream's buffer |
| Backpressure by thresholds | the receive queue's bound |
| Consumed and examined | the kernel's pause point: what is not consumed stays, and nothing decided is looked at twice |
| The writer serializes straight into transport memory (`GetSpan`, `Advance`) | `io::send_ring` ([06-streams.md](06-streams.md#the-send-ring)) |

**What does not work**

- **The parser is handed a sequence.** Microsoft's guide says processing it "can be
  challenging", that integer-offset `Slice` and `GetPosition` are linear in the
  segment count, and recommends two code paths.
- **A boundary can fall anywhere and nothing can be asked to be contiguous**; the
  consumer copies to a scratch buffer itself (m).
- **The sequence and its positions are heavy values**, so even the single-segment
  case pays to discover that it is one (m).
- **Views die at `AdvanceTo`**, and a buffer cannot be detached and owned, so data
  that must outlive the read is copied (m).
- **The pipe is a two-party object**: a lock, a scheduler choice, a hop between
  producer and consumer, and a second pipe pair wherever a stream-shaped layer such
  as TLS sits in between (m).

**The lesson: the parser must see the simple sequential buffer.** In C++ the two
code paths Microsoft recommends can be generated from one source, which is what the
kernel below does.

## The kernel

```cpp
template <class It, class End, class Sink>
parse::status run(state& s, It& pos, End end, Sink& sink) {
  for (;;) {
    switch (s) {
      // ... decide the next token from [pos, end), hand it to the sink,
      //     advance pos and s; or pause ...
    }
    if (parse::yield_now(pos)) return parse::status::yielded;
  }
}
```

Its contract:

- **Synchronous and stateless outside `state`.** No stream, no buffer type, no
  coroutine. `state` is the position in the grammar: a small enum, plus counters a
  protocol needs (a length being accumulated).
- **It runs on.** With a fast iterator it goes from token to token with its position
  in registers until the input ends or the message does. There is no return or
  state store per token.
- **It pauses anywhere, cleanly.** When the input ends it has handed the sink every
  byte already decided, as a piece marked "more to come" if a token is unfinished,
  and returns `need_more` with `pos` at the first byte it could not decide. What
  remains before `end` is shorter than the lookahead.
- **It leaves when its iterator says so.** `parse::yield_now(pos)` is a trait of the
  iterator, asked at each point where the kernel could resume: constant false for
  pointers (the check disappears), and for a seam iterator true once it has crossed
  into the next buffer.
- **Its source has no fast-and-slow branches.** It is written on a small vocabulary
  of helpers (`parse::find`, `parse::load`, `parse::match`) that are vector code for
  contiguous iterators, using the slop when the buffer promises it, and plain loops
  otherwise.

## Seams

The rule: **the slow iterator is for a decision that straddles a seam, never for a
token's body.** A value that starts two bytes before a seam and runs 4 KiB past it
must not be walked byte by byte.

Because the kernel pauses with everything decidable already handed over:

- **Nothing left undecided** (the buffer ended inside a name or a value, or exactly
  between tokens): the wrapper moves to the next buffer and calls the pointer
  instantiation again. Most seams are like this, and they cost one call.
- **A few bytes left undecided** (the buffer ended inside a possible delimiter): the
  wrapper calls the same kernel with a seam-aware iterator over those bytes and the
  buffers that follow. The kernel resolves that one decision; `yield_now` turns
  true as soon as its position is in the next buffer; it returns, and the wrapper
  continues there with pointers.

The seam iterator's increment has a branch and its instantiation is compiled cold
and for size. Neither matters: it runs for a handful of bytes.

## The wrapper and its strategies

The kernel's contract is the only fixed part. How a seam is handled is a template
argument of the wrapper (the owner: "we aren't even limited to one approach"), so a
composition picks per protocol and stream, and an unselected strategy adds no code.

| Strategy | At a seam | Costs | Suits |
|---|---|---|---|
| Seam iterator | call the kernel with the seam iterator for the undecided bytes; continue with pointers | a cold second instantiation of each kernel; copies nothing | hosted and server builds |
| Copy to sequential and recall | copy the undecided bytes and what follows into a contiguous scratch area; call the pointer instantiation again | a copy; no second instantiation | the smallest code (the constrained profile) |
| Carry into headroom | copy the undecided bytes into the next buffer's headroom, in front of its data; continue with pointers | a few bytes copied; needs a stream whose buffers have headroom | native TCP (the frame's spent headers) and TLS (the record header, the previous record's tag) |
| No seams: append | one buffer per connection; the stream receives directly behind the unconsumed bytes (`read_into`), compacted when full | a buffer held while a message is partial | what the HTTP server does today; any stream with `read_into` |
| No seams: adjacent | an incremental buffer ring continues each receive behind the last | needs kernel 6.12; a seam only at the end of each large buffer | io_uring |

The last two are refill policies of the reader, not seam strategies proper: they
give the parser the owner's "simple sequential buffer", and one of the first three
remains as the correctness path for the seams that still occur.

The wrapper is `io::reader` over a stream, a plain object inside the connection's
coroutine (no lock, no scheduler, no second party). The coroutine awaits the stream
between kernel runs; the kernel itself never suspends. The same kernel runs over a
whole input (a datagram, a test, a fuzz input) with no wrapper at all.

`parse::check_splits(kernel, input)` runs a kernel under every strategy at every cut
and compares the tokens with the whole parse. Equivalence is then a test every
parser gets, including under fuzzing, not a property each author argues.

## Whole tokens and pieces

A kernel always can emit pieces; whether the layer above sees them is decided per
token by the protocol library, and implemented by the wrapper:

- **Whole**: a token that came in one piece is passed through as a view into the
  received buffer. One that came in several is joined into storage the protocol
  provides (a small per-connection buffer, or the message's arena) with a plain
  copy at memory speed. The consumer has one code path and always sees a span.
- **Pieces**: delivered as they lie, for what has no useful bound: a body, perhaps a
  request target.

For HTTP (the owner): "i'd expect a low-level HTTP message API to return a full
header name at once, but chunking header values could be argued for. so the HTTP code
would have a little bit of potential atom stitching to do". So a field name is
always whole, joined by `http` when it straddles. Whether values are whole or in
pieces at the lowest level is left open; the lesson from pipelines argues for whole
as the default, with pieces as an explicit choice.

Tokens within the lookahead (an HTTP/2 frame header, a QUIC integer) are always
whole: the seam handling makes them contiguous.

Payloads are not parsed. `reader.take(n)` hands them out as parts of the received
buffers ([05-buffers.md](05-buffers.md)), to the application, to a file write or to
another stream's `write`, without a copy.

## Using the parsed data

Parsed values are views into received buffers. What keeps the buffers alive, and how
much memory that can pin:

- A message owns a small list of held buffers (a few leases, inline). The reader
  adds each buffer the message's views point into; they are released when the
  message is done. A typical request head lies in one buffer: one lease held, no
  copy, every name and value a plain `string_view`.
- **Holding must be bounded.** A sender that drips one byte per segment would pin a
  whole buffer per byte on a plain buffer ring. Two defences: incremental buffer
  rings (the drip lands in one buffer), and a rule in the reader that a buffer
  holding less than a threshold is not held, its views being copied into the
  message's arena instead.
- Names are matched as they are parsed (a whole name, compared against the known
  set without copying); `Content-Length` and similar are converted on the spot;
  only fields kept for the application become held views.
- This changes `http::request_head`, whose fields today are views into one
  contiguous head held in a per-connection buffer.

## Worked example: CRLF CRLF

The owner's example. The end of a head is the CRLF that ends the last field line
followed by the CRLF of the empty line. Deciding that a value has ended needs three
bytes (CRLF and one more, which must not be a space or tab); recognising the empty
line needs two.

Input `...Accept: */*\r\n\r\n` followed by the body, with every way the four bytes
can fall across buffers A and B, under the seam-iterator strategy:

| A ends with | Pointer run in A | Left undecided | At the seam | Pointer run in B |
|---|---|---|---|---|
| `*/*\r\n\r\n` | value `*/*` whole; empty line; head done | nothing | no seam inside the head | the body |
| `*/*\r\n\r` | value `*/*` whole (CRLF, then a byte that is not a fold); empty line has 1 byte of 2 | `\r` | seam iterator: 2 steps, head done | the body |
| `*/*\r\n` | piece `*/*`; cannot tell a fold yet | `\r\n` | seam iterator: 2 steps, value ends | empty line; head done |
| `*/*\r` | piece `*/*`; a CR with nothing after it | `\r` | seam iterator: 2 steps, value ends | empty line; head done |
| `*/` | piece `*/` | nothing | next buffer, pointers | piece `*`, value ends; head done |

In every case no byte already parsed is moved, nothing is copied, the kernel never
sees a split delimiter, and the slow iterator takes two steps. In the two "piece
`*/*`" rows the value's final piece is empty; the wrapper sees one piece and passes
it through as a whole view.

Under "carry into headroom" the same rows copy one or two bytes into B's headroom
and use no slow iterator. Under "append" or "adjacent" the four bytes are contiguous
and none of this happens.

The same bytes under what exists today: the server accumulates the head in one
connection buffer kept for the connection's life, and pipelined leftovers are moved
to its front.

## What the probes showed

Two scratch programs, compiled with GCC 14 through `tools/probe.py`. They are not
committed.

1. A field-block kernel using only forward-iterator operations, instantiated for
   `const char*` and for a seam iterator over a list of segments, returning one
   token per call. It parsed a 43-byte input identically to the whole parse at all
   990 ways of cutting it into three buffers (empty buffers included).
2. The kernel as designed above: it pauses inside tokens, emits pieces, runs on
   with pointers and yields from the seam iterator once past the seam. Over an
   89-byte input cut into three non-empty buffers in all 3828 ways: every cut parsed
   identically; of 7304 seams, 779 (10.7%) needed the seam iterator at all; each use
   took exactly 2 increments. The share is high because the sample is dense in
   delimiters and cut at every byte.

They show the mechanism is expressible and correct. They say nothing about speed,
and their pointer paths were plain loops, not vector scans.

## Considered and not chosen

- **A coroutine kernel.** It would replace the state enum with straight-line code.
  But a coroutine is one instantiation with one iterator type fixed in its frame,
  so it cannot be re-entered with a seam iterator; it needs a frame whose size is
  not a compile-time constant; and whether compilers inline its resume is not
  something to assume. The owner (2026-12-11): "lets skip the coroutine then."
- **A per-connection stitch buffer** sized to the largest token, into which a
  straddling token is copied. Superseded: once the kernel pauses inside tokens,
  only the lookahead ever needs to be contiguous.
- **A reserve of 64 to 256 bytes in every buffer** so whole field lines could be
  stitched in place. Superseded for the same reason (the owner: "an entire header
  line isn't what i'd use. HTTP's requirement might be very small, like 4 bytes").
- **One token per kernel call** as the only mode. It is correct, and too slow for
  the fast path: the kernel should run on, and stop early only when its iterator
  asks.
- **A sequence type or cursor in the public API**, for the reasons above.

## Hazards and limits

- **Slop is an over-read** of stale bytes in the same buffer. The helpers must mask
  them out of every result. It stays inside one allocation, so sanitizers accept
  it. Whether the project wants that for buffers that held another connection's
  data is a decision; zeroing 32 or 64 bytes on release is the conservative answer.
- **Slow senders** still need the stream's timeouts. Because the kernel never
  re-reads decided bytes, a drip costs linear work, not quadratic; joining a whole
  token from many pieces is bounded by the protocol's limit on that token.
- **Limits are policy again.** The machinery puts no bound on token size; each
  protocol enforces its own by counting.
- **Margins are not guaranteed everywhere.** A part cut from a shared packet (a QUIC
  or HTTP/2 stream's data) has other streams' bytes on either side: no headroom, no
  slop. The seam-iterator and copy strategies need neither.

## To verify

1. The pointer instantiation of a real kernel against the existing parser: the
   request-head benchmark (763 ns for a 480-byte head today), unsplit and split at
   every offset.
2. The helpers as vector code with and without slop, on GCC 14 and clang 20.
3. Code size of the cold seam instantiation, on the constrained profile in
   particular, against copy-and-recall.
4. The refill policies against each other on the same kernel: carry, append,
   adjacent.
5. That a native-stack frame and a TLS record leave the headroom and slop claimed (a
   frame filled to its end may have only the checksum's 4 bytes after it).
6. Incremental buffer rings on this kernel (the installed header lacks the define;
   the backend supplies its own, as it does the others).
7. The memory bound under a one-byte drip.

## Where the design came from

In the order the discussion reached them, all on 2026-12-11:

- the owner: a parser written once and adapted with templates and helper types;
- the owner: reserved areas before and after the data, so a straddle copies only a
  handful of bytes and needs no separate buffer;
- the owner: the unit is small, like the 4 bytes of CRLF CRLF, with values returned
  in chunks; HTTP delivers names whole and does a little stitching itself;
- the owner: the lessons of System.IO.Pipelines, and the simple sequential buffer as
  the thing to preserve;
- the owner: an iterator-based kernel with a wrapper that calls it again with a
  seam-aware shim; several wrapper strategies over one kernel; a mode, selected by a
  trait of the iterator, in which the kernel returns as soon as it can, so the slow
  iterator is used as little as possible;
- this review: the research, the pause-inside-a-token rule that bounds the slow
  iterator by the lookahead, the refill policies, held buffers, the split-testing
  helper, and the probes.

## Sources

Read for this review:

- protobuf and upb `EpsCopyInputStream`:
  <https://flutter.googlesource.com/third_party/protobuf/+/HEAD/upb/wire/eps_copy_input_stream.h>
- .NET buffers and pipelines guides:
  <https://learn.microsoft.com/en-us/dotnet/standard/io/buffers>,
  <https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines>,
  <https://learn.microsoft.com/en-us/dotnet/api/system.io.pipelines.pipereader.advanceto>
- Kestrel `HttpParser.cs`:
  <https://source.dot.net/Microsoft.AspNetCore.Server.Kestrel.Core/Internal/Http/HttpParser.cs.html>
- parsecore: <https://github.com/scalablecory/parsecore>
- picohttpparser: <https://github.com/h2o/picohttpparser>
- winnow, "Parsing Partial Input": <https://docs.rs/winnow/1.0.0/winnow/_topic/partial/>
- NetBSD mbuf(9): <https://man.netbsd.org/mbuf.9>
- nginx `ngx_http_request.c`:
  <https://nginx.googlesource.com/nginx/+/nginx/src/http/ngx_http_request.c>
- io_uring incremental buffer consumption:
  <https://patchwork.kernel.org/project/io-uring/patch/20240827152500.295643-6-axboe@kernel.dk>,
  <https://man7.org/linux/man-pages/man7/io_uring_provided_buffers.7.html>
- In the project: `libraries/net/http/include/vtr/http/parser.hpp` and the `http`
  README's parser numbers.
