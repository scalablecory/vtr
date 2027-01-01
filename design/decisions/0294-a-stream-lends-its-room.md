# 0294: Who writes a response gets a room, and writes slices of it in any order

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `libraries/net/http/`, `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/web-server/`, `libraries/io/async-io/`

A handler awaits a buffer, fills slices of it in any order, and writes them. **The order
of the writes is the order of the body.** The first step is HTTP/2 alone and changes no
layer below. HTTP/2 and HTTP/1.1 (steps 1 and 2) are built; the contract was compiled and
run in a model before (Evidence). How the bytes get to the card with fewer copies is a
matter of its own, which this doesn't need: `plan/adhoc/phase-16-copies.md`.

## Context

The owner, 2026-12-31, in this order:

1. "I think we should have a test of HTTP/2: multiple streams active, all making small
   writes. What I'd expect is somewhat complex: the TLS layer sits on TCP. the TLS layer
   will know the maximum payload it can fit in one packet. the H2 layer sits on TLS. the
   H2 layer will know the ideal minimum payload the TLS layer wants in order to completely
   fill a TCP packet. Do you see what I'm getting at? I'd expect our concepts to handle
   much of this in a generic way for streams."
2. "And the H2 layer would ideally expose ideal minimum to the response writer. The H2
   layer would use flushing to coalesce for it's lower layer."
3. "I also wonder if we should have something like System.IO.Pipelines: thr upper layer
   doesn't hand the lower layer a buffer to write, but instead the lower layer will hand
   the upper layer a buffer with this info embedded in it."
4. "This design makes lost packets easier doesn't it? It puts the TCP layer in control of
   its buffers, it can hold them as long as it needs in order to satisfy the protocol, and
   then reuse them."
5. "I wonder if there is an awaitable get-send-buffer operation. Once the caller has the
   buffer it can fill and commit it synchronously."
6. "A middle buffer may be needed"
7. "The lower layer could lend a buffer and let the caller write chunks of it out of
   order. That enables concurrent buffer filling."
8. "The strat I imagined was: `buf=send_room(); write(buf.slice(...), more);
   write(buf.slice(...), flush); buf.consume(...);` The slices can be filled independently.
   The first write can be later in the buffer, it will go out first."

Sentence 8 is the shape. 1 to 3 ask for the packet's numbers beside it (item 9), 4 is
about the layers below (the note on copies), 6 says where the buffer is: it is the
response's own, since in TCP's ring or in a TLS record a gap would stop every stream.

## Decision

### The shape

```cpp
auto buf = co_await out.send_room();   // a buffer
if (!buf)
  co_return;                           // the response has ended or failed: nothing to say
fill(buf.slice(6, 6), "first ");
fill(buf.slice(0, 6), "second");
out.write(buf.slice(6, 6), io::more);
out.write(buf.slice(0, 6), io::flush); // the peer reads "first second"
buf.consume(12);
```

This is the owner's sketch with `co_await`, `out.` and `io::`. Many lines from one room:

```cpp
http::room buf;
for (const auto& each : events) {
  if (buf.size() < 32 && !(buf = co_await out.send_room()))
    co_return;
  auto line = buf.slice(0, 32);
  const std::size_t n = print(line.bytes(), each);
  out.write(std::move(line).first(n), io::write);
  buf.consume(n);
}
```

A file, three slices of one buffer read at once. Each is written as soon as all in front
of it are, by the program, whose order it is:

```cpp
vtr::task<void> part(in_order& to, std::size_t i, http::slice into, file& from, std::size_t at) {
  const std::size_t want = std::min(into.bytes().size(), from.size() - at);
  const auto got = co_await from.read(at, into.lease()); // the read owns the slice meanwhile
  to.done(i, std::move(into), want, got.buffer.size());
}
void in_order::done(std::size_t i, http::slice&& part, std::size_t want, std::size_t got) {
  if (got != want)
    return out.abort();                                  // a hole in the file
  there[i] = std::move(part).first(got);
  for (; next < 3 && there[next]; ++next)
    out.write(std::move(*there[next]));
}
```

### The contract

- **0. The handler's signature says that it takes rooms:**
  `stream(request, body, http::room_stream auto& out)`. One that takes any `auto& out`
  pays nothing: the list isn't in the stream's record and nothing is compiled in. That is
  what makes "+0" true for a program that streams and takes no room. For the versions
  without rooms a second `stream` stands beside it, with `http::plain_stream auto& out`.
  - One case needs a flag, `static constexpr bool takes_rooms = true;`: one function for
    every version, with the question inside,

    ```cpp
    vtr::task<void> stream(const http::request_head& request, auto& body, auto& out) {
      if constexpr (http::room_stream<decltype(out)>) ...
    ```

    Its signature is that of a handler which never asks, and C++ shows a server no more
    than the signature. The same holds for a pair whose second takes any `auto& out`.
  - Both without the flag, and `send_room()` in a handler that didn't ask, don't compile,
    and the message has the line to write. None gets "no rooms" in silence.
- **1. `send_room()`** gives a whole buffer of the response's pool, less the 100 bytes or
  so at its front in which the counts lie. One size and no other: who writes small things
  keeps the room and goes on in it.
- **2. `write(slice, mode)` takes the slice, and never waits.** Its place in the body is
  taken at the call, as 0119 item 2 has it for `io::stream`. So one task fills the second
  slice while the first is on its way, and calls without an await between them stay
  together, whoever else writes. False: the response has ended. `more` is the default, as
  for a response's other writes; **a buffer's worth goes by itself,** as text does, so a
  file written with `more` doesn't wait for its end. A slice in a variable needs
  `std::move`, and is gone then.
  - The older writes (`co_await out.write(text)`) stay, and are tasks. **One order holds
    for both:** a slice's write first puts text that is still gathered into the list, as a
    piece of its own; a text's write goes behind the slices written before it runs.
  - Pieces that touch become one. What was declared as the length is held against each
    slice at its write, as today.
- **3. `consume(n)` means "I'm done with the first n",** and the next slice counts from
  behind them. It says nothing about when the memory is free: only who sends knows that.
- **4. A buffer is held by a count in its front,** as `vtr::share()` does it. The room,
  each slice, each lease of one and each entry of the list hold one; the last gives the
  buffer back. The front also has what is written, how many entries and leases there are,
  and the response, so a slice needs no memory of its own and `lease()` allocates nothing.
  It isn't `share()` itself, whose slices can't be filled and whose front has no place for
  these. All counts are of one core: a read that another thread completes comes back to
  the connection's core before its lease ends.
- **5. The list lies in the stream's own record,** not in the handler's frame, and grows
  in the response's memory. Where that is refused, the response fails (item 6).

### An answer is whole, or it is seen to be cut

- **6. Refused memory fails the response,** a refused buffer and a refused entry alike, as
  `no_buffer()` does today (`server_stream.hpp:288`): 503 before the head, a reset after
  it. The room is empty then, and the handler has only to return. So a refusal never ends
  as a shorter answer that looks whole. A refused frame of a wait throws, and has failed
  the response first, so a handler that catches it can't end one either.
- **7. A write that was forgotten** is found where that costs nothing:
  - with a declared length, by `finish()`, as today;
  - when a slice's **lease is still out at a normal end**: a read runs into a response
    that says it is complete, so it fails.
  - **Not found:** a slice that was filled, or read into, and then dropped. A file's last
    read gives nothing and ends in just that way, so it is no sign of a mistake. The guide
    says: declare the length where it is known.

### What can go wrong

| What a program does | What happens |
|---|---|
| Takes a slice over bytes that it has written, without `consume` | **panics, whether or not they have been sent.** So `for (...) { fill(buf.slice(0, n)); out.write(buf.slice(0, n)); }` stops at its second turn, on the first run, and not only when a peer is slow |
| Writes a slice that overlaps a written one (two were taken before) | panics |
| Fills a slice by a pointer kept from before its write | the peer may get either text. Only that body is harmed. A debug build sums a slice at its write and compares when it is sent |
| **Writes a slice longer than what it filled,** or consumes too early and slices behind | **the peer gets what the buffer held before, perhaps another user's bytes.** `first(n)` with what the printer said is the cure, in the guide and in each example. A debug build fills a new room with a pattern made from the buffer's address and panics at a write that ends in eight bytes of it, but for a slice that was read into. Not with `0xdd` (0251 item 6): a client could send those bytes, have them echoed, and stop the program |
| Slices, consumes or cuts past the end | panics, in release too |
| Never writes a slice, or drops the room | those bytes aren't sent (item 7). An exception that leaves the handler fails the response, as today |
| Writes after a reset, or after the client left | false. The list lets go at once, a read under way when it ends. Who waits is woken |
| Keeps a room, a slice or a read past the response's end | **harmless.** The response lets go of its buffers when it ends, each then has nobody, and a write says false |
| Hoards rooms | refused memory, at once, and this response fails. The pool is dry for others meanwhile |
| Takes a room, then awaits an event | right, but it holds 4 KiB: 40 MB for 10,000 clients. The guide: **ask for the room after the event** |

What a room knows of its writes is at most four stretches; those that touch are one, and
`consume` forgets what lies in front. **A handler that does nothing wrong is never
stopped,** so with a fifth the shortest is forgotten: its bytes written a second time are
then not found. (A fifth that joined the nearest two would accuse whoever fills the gap
between them, which ten slices written out of order do.)

**A response without a body** (HEAD, 204, 304) takes what is written as any other, so its
handler needs no case for it. Its head goes when a body's first bytes would: at a level
other than `more`, a `flush()`, or a buffer's worth. From then on `send_room` gives empty
rooms and a text's write says false, as after a client that left, so a page without an end
ends.

### Who waits, for how long

- **8. `send_room` waits while four buffers of this response are on their way:** buffers
  with a slice in the list, whether it has 12 bytes or 4,000. So a slow peer holds four
  buffers of a response, and one more for each of its writers. A room in hand that has
  nothing in the list doesn't count, so nobody waits for a writer, itself or another.

| Who | For what | How long at most |
|---|---|---|
| `send_room`, four on their way | that one of them is sent. All in them is written, so no writer has to act. At the bound `more` is redeemed: the wait itself starts the sending | `write_timeout`, as `post()` today, then the response is reset. HTTP/2's `window_timeout` is off by default and isn't what ends it |
| The second in line | the same. One is woken for each buffer that comes free, and wakes the next when it goes, whether it took its room or was destroyed | the same, anew with each buffer that is sent: the client reads |
| `flush()`, any number of writers at once | that the list is with the layer below: the head has gone, and the rest follows as the client's window lets it | the same |
| `finish()` | the same. The handler's task then ends, and the list goes on without it | the same; what is left of the list is under `window_timeout`, as text's last buffer is |
| HTTP/1.1's connection (below), one send of a buffer's worth at most | the stream | `write_timeout` |
| A handler's `flush()` and `100 Continue` over HTTP/1.1 | that send | the sum of what is in front, each bounded |
| HTTP/2's loop, nothing written | a write, or what else it reads | as today |

All end with the connection. None hears the stop in HTTP/2: what a handler wrote before it
returned is sent whole, its last word after a stop included, and what is left of a
response a `write_timeout` after the stop is reset. A head that goes after the stop starts
that time anew for the connection: the bound is the streams open at the stop times
`write_timeout`, 50 minutes for 100 streams and 30 s. It stays so (the lead's decision,
2026-12-31): a time for each stream would cost 800 bytes a connection, and no client can
bring the long end about, only handlers that hear their stop and then begin their answers
one after the other. (`send_room` heard the stop until
2026-12-31: a last word that needed a room was lost.) **A wake is posted,** never run
inside the sender (`server_stream.hpp:7-10`). Nobody waits for memory. A connection holds
at most what its streams hold, each four buffers and a room in hand: nothing bounds it
further.

**Every writer of any length has back-pressure:** the loop above by `send_room`, text by
`co_await out.write(text)`, as today. A writer that takes no `co_await` (a JSON writer
over the list) isn't offered: it would hold a whole answer in memory.

### Each version of HTTP

- **HTTP/2.** The connection's loop is who sends. It puts a stream's pieces into its
  output with today's `write_data`, a frame for each piece, by the priority it uses today.
  No slice is under a write of the stream below, so a reset frees all at once. Windows are
  debited at the frame. `flush` wakes the loop, as `flush()` does, and the slice goes at
  the handler's next wait; before a long computation the handler awaits `flush()` (0293,
  item 3).
- **HTTP/1.1.** Without rooms nobody sends there but the handler. For a handler with rooms
  **the connection sends**, as HTTP/2's loop does: it starts the handler, has control
  again when the handler first suspends, sends what is written, and waits for a write or
  the end. (A second task that sends was the first plan. It needs a queue for every other
  write of the connection, and a wake for each small answer.) The whole design:
  [phase-16-details.md](../../plan/adhoc/phase-16-details.md), "Rooms over HTTP/1.1".
  - **The handler never writes to the stream,** so there are no two writers, which are a
    panic in our TCP (`stack.cpp:87`). `100 Continue` is asked of the connection.
  - **What is written goes when the handler suspends or ends,** a slice with `io::flush`
    too, or at an awaited `flush()`, which here waits until the stream has the bytes.
  - **A small answer stays as it is.** Its handler has ended when the connection has
    control again, so the length is known: head and slices in one send, with a
    Content-Length; and a handler that throws first can still answer 500.
  - `100 Continue` isn't sent once the final head has gone. Held answers to earlier
    requests go in front. HEAD and 204 count slices and drop them. `abort()` drops the
    list and closes when the send under way has ended. Trailers go with `finish()`.
  - The stop cuts none of its sends at once, and gives them one `write_timeout` together,
    as over HTTP/2.
  - A refused frame of the handler's own is its 500. A refused frame of the connection
    itself ends the connection without an answer, as for every handler.
  - A handler that takes no rooms is run as today, and pays nothing.
- **HTTP/3.** The slices are copied into the stream's ring, as text is today; `send_room`
  waits beside `write_window`.

### The packet's numbers

- **9. `buf.fill()` says how many bytes fill the packet that is begun, and how many each
  further one.** Each stream below answers `next_packets()`: TCP from what waits in its
  ring, TLS takes off 22 for its record, HTTP/2 9 for a frame. **HTTP/2 counts what all
  its streams have waiting,** not only this one: else eight streams are each told that the
  whole packet is theirs. It is a hint, right at that moment. 0, 0 is "not known", as over
  a system's socket.
  - Its user: a stream of small rows that writes with `more` until `first` is reached, and
    then with `write`. It comes with that user (step 4), not before.

## Steps

The shape first, and small, so that a person can use it and judge it.

| Step | What | What the others give until then | Judged by |
|---|---|---|---|
| 1. HTTP/2 | `http::room`, `http::slice`, the list, `send_room` and `write` in `http2`'s `response_stream` | HTTP/1.1 and HTTP/3 don't have `send_room`: a handler that calls it doesn't compile for a server of theirs, and the message says so (a `requires` with that text). Its text writes work everywhere | the shared suite below; three examples that people read: the sketch, the lines, the file. `footprint.py diff` +0 for an image whose handler takes no room; a small answer without a room not dearer |
| 2. HTTP/1.1 | the connection sends while the handler runs | HTTP/3 as above | the same suite and the same three handlers, unchanged. A client that sends `Expect`, reads slowly, and whose handler writes slices and then reads its body. A small answer: one send, Content-Length, cycles as before. The handler's frames and the cycles counted |
| 3. HTTP/3 | slices into the stream's ring | | the same suite and handlers. From here `web-server` offers it to every handler |
| 4. The packet's numbers | `next_packets()` in TCP, TLS and HTTP/2; `fill()` | 0, 0 | the owner's first sentence: 8 streams with small writes, packets counted in `web_server_units_test`, with and without it |

None of them needs 0293's later steps or fewer copies, and none of 0293's steps builds
`next_packets()`: it is this step 4's. The first step's code gets a fresh reader, before
its documents.

**The shared suite** runs over all three versions as each arrives (step 1 over HTTP/2 on
the simulated stream, Linux and the native stack): each row of the table of what can go
wrong; refused memory at each place, before and after the head; a peer that reads nothing,
with 12-byte slices, which holds four buffers and not 1,366; two writers; text and slices
mixed; a client that leaves with a read, a write and a waiter under way; a short read in a
file's middle; a declared length passed and not met; and that a quiet connection holds
nothing.

**Left out until a user asks:** what is left of a room for the next small one (a loop
keeps its room), a long slice lent to TCP until its acknowledgment, a writer over the list
without an await.

**`io::send_ring`** has a `co_await room(n)` too (`testing/send_ring.hpp`). It isn't this:
one producer has one reservation at a time, its bytes go in the ring's order, and they are
released in that order, so parts read at once or a head behind its body have no place in
it. It would also be a whole ring for each response. Nothing uses it but its tests and one
case of the stream contract. **Step 1 takes it out of `io` and into that contract's own
files,** so there is one room. Alternative: keep it for programs on a raw `io::stream`;
none is known.

## Alternatives

| | What | Why not |
|---|---|---|
| A | Only say what fills a packet | a part of this (item 9); the program still copies text into a buffer that it can't see |
| B | A room in TCP's ring or a TLS record, by a callback | makes most mistakes impossible, but reads badly, and is one piece at a time |
| C | The same room, awaited | a KeyUpdate would be sealed over a room that is held; a gap stops all streams; checks at run time for each |
| D1 | A room is a place in the body, and `commit` fills it | a head behind its body, and a part of unknown size with others behind it, have no answer; a writer that takes all places waits for itself |
| **D2** | **This: the write sets the order** | |

D1 does three things better: it sorts a file's parts by itself, a forgotten part fails the
response, and HTTP/2's frame header lies in front of the bytes. None is a reason to have
both.

**What others do.** [System.IO.Pipelines](https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines)
gives one place at a time (`GetMemory`, `Advance`, `FlushAsync`), and its page lists the
mistakes: writing after `Advance`, asking during a flush. [Kestrel's
HTTP/2](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2OutputProducer.cs)
has a pipe for each stream, copied behind a frame header into the connection's: a middle
buffer, as here. [nghttp2](https://nghttp2.org/documentation/types.html) calls the program
with a buffer and a length. [MsQuic](https://github.com/microsoft/msquic/blob/main/docs/Streams.md)
copies, or keeps the program's buffers until the acknowledgment. Not checked: hyper, Netty.

## What is not known

| Question | Measurement |
|---|---|
| How fast is a file on a real line and disk, where processors count too? | with step 3, over `web-server` |

What step 2 answered (2027-01-01): a small answer over HTTP/1.1 costs 4,771 instructions
in a room and 4,002 as text, server and all (`http_bench`, 16 bytes, linux-clang). A
handler without rooms costs no more than before.

What step 1 answered (2026-12-31):

- **Four buffers are right, when they are of 16 KiB.** 4 MiB in rooms, over the native
  stack in a simulated network (so by no computer's load), the disk taking 0.2 ms for a
  part, the client's window 65,535 bytes: with a line of 5 ms each way 881 ms with two
  buffers, 680 with four and 680 with sixteen; with 40 ms, 7,041, 5,440 and 5,440. Four
  times 16 KiB is that window, so it is full again when the client opens it. With a window
  of 1 MiB sixteen gain 2.5% at most. **With buffers of 4 KiB four are too few there:**
  1,070 ms and 8,521. So a pool for files has 16 KiB, as the example says.
- **A room costs a small answer 700 to 800 instructions** more than `write(text)`, of
  27,000 with the client and the simulated connection in them (`http2_stream_bench`), in a
  dozen small functions. A handler of text pays nothing: rooms add no code to `hello_web`
  or to the streaming server without them.
- **Pieces are short only where the order is broken.** 10,000 lines from rooms take as
  many frames as the same lines as text; the sketch's two halves take two, where text
  takes one.
- **Four stretches are more than the three examples need:** none ever has two, since what
  is written next to what was written joins it. Real handlers haven't been counted.
- **What the first code had wrong,** found by a fresh reader and shown by a test each: a
  flush that said true with bytes unsent, a finished answer reset by a graceful stop, a
  HEAD whose head never went, two flushes at once of which one waited for `write_timeout`.
  The random test then had no small window, no stop and no HEAD in it. It has them now
  (`http2_rooms_random_test.cpp`), and found one more: a buffer kept by a stopped
  handler's frame until the connection had closed.

## Evidence

The model of 2026-12-31 isn't kept in the tree. It has stand-ins for the pool, the disk
and the loop that sends, and the tree's own leases, tasks and levels. With GCC 14 and
Clang 20, also under the address and undefined-behaviour sanitizers, the three handlers
above ran 600 rounds against peers of random speed, with file parts in random order and
short reads: `send_room` waited 5,109 times, each body came whole or was seen to be cut,
three responses never had more than 15 buffers together, and none was held at the end. The
rows of the table that a program can run did what they say, but for the debug sum. **Not
modelled:** windows and priorities, heads, trailers, cancellation, time-outs, text beside
slices, HTTP/1.1's sender, a system's socket.

An earlier model of D2 with TLS and TCP under it showed that a room makes no coroutine
frame. Its cycle counts were taken with a counter that moves in steps of 34; what they
said of single slices lies under two steps, and is left out here.
