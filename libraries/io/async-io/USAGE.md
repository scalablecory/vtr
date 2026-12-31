# async-io: write the protocol once, run it on any connection

A protocol is a conversation: read until the other side has said enough, answer, hang up.
The same conversation has to run over the operating system's TCP, over a network stack
with no operating system under it, and inside a test that loses and cuts what is sent.
async-io is what those have in common: a `byte_stream` is anything that you can
`co_await` a `read` and a `write` of, and `shutdown_write` and `close` at once, and a
function written for `io::byte_stream` runs on each of them unchanged. Beside the concepts
it gives the pieces every protocol needs: `write_all`, cancellation, and `within`, a time
limit for any call.

It has no sockets of its own: io_uring's (`uring`), the native stack's (`netstack`) and
the simulator's (`simulation`) implement it. A program that only ever runs on Linux, with
a few connections at a time, does the same with blocking `recv` and `send`, a thread for
each connection and `SO_RCVTIMEO` for the limit: we wrote this page's server and its rude
visitors that way in 70 lines, about as many, with nothing new to learn. Reach for
async-io when the code has to run without an operating system too, in a simulated test, or
for thousands of connections on one thread.

## A first program

A server greets three visitors by name, over TCP on this machine, through io_uring, each
visit in a task of its own:

<!-- example: examples/async_io_first.cpp -->
```cpp
// A greeting over TCP on this machine: a server greets three visitors by name, through
// io_uring, each visit in a task of its own. The protocol (greet.hpp) is written for any
// byte stream.
#include "greet.hpp"

#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {

// One visit; a failed connection ends this visit only.
vtr::task<void> welcome(vtr::uring::tcp_stream visitor, vtr::buffer_pool& buffers) {
  try {
    const visit_end end = co_await greet(visitor, buffers);
    std::printf("server: %s\n", describe(end).data());
  } catch (const vtr::failure& f) {
    std::printf("server: the visit failed: %s\n", f.what());
  }
}

// Takes each visitor into a task of its own, so that a slow one holds up no other, until
// the listener is closed.
vtr::task<void> serve(vtr::exec::executor& loop, vtr::uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers) {
  for (;;) {
    auto visitor = co_await listener.accept();
    if (!visitor) {
      if (visitor.error() == io::error::closed)
        co_return;
      // Out of descriptors or memory: wait before the next accept, so a failure is no spin.
      co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});
      continue;
    }
    if (!loop.spawn(welcome(std::move(*visitor), buffers)))
      std::printf("server: no memory for a visit: hung up\n");
  }
}

// Says its name, then reads what comes back until the server hangs up.
vtr::task<std::string> visit(vtr::uring::ring& ring, io::ipv4_endpoint server,
                             vtr::buffer_pool& buffers, std::string_view name) {
  try {
    auto connected = co_await vtr::uring::connect(ring, server);
    if (!connected)
      co_return "no connection";
    vtr::lease line = buffers.try_acquire();
    if (line.empty())
      co_return "no memory";
    line.append(name);
    line.append("\n");
    auto sent = co_await io::write_all(*connected, std::move(line));
    if (!sent.status)
      co_return "not sent";
    vtr::lease answer = buffers.try_acquire();
    while (!answer.empty() && answer.tailroom() > 0) {
      auto read = co_await connected->read(std::move(answer));
      answer = std::move(read.buffer);
      if (!read.status || *read.status == 0)
        break;
    }
    co_return std::string(reinterpret_cast<const char*>(answer.bytes().data()), answer.size());
  } catch (const vtr::failure& f) {
    co_return f.what();
  }
}

// The three visitors at once; when they have all gone, the server closes.
vtr::task<void> guests(vtr::uring::ring& ring, vtr::uring::tcp_listener& listener,
                       vtr::buffer_pool& buffers, std::array<std::string, 3>& heard) {
  const io::ipv4_endpoint at = listener.local_endpoint();
  std::tie(heard[0], heard[1], heard[2]) =
      co_await vtr::when_all(visit(ring, at, buffers, "Ada"), visit(ring, at, buffers, "Grace"),
                             visit(ring, at, buffers, "Edsger"));
  listener.close(); // the server's accept then ends closed
}

vtr::task<void> afternoon(vtr::exec::executor& loop, vtr::uring::ring& ring,
                          vtr::uring::tcp_listener& listener, vtr::buffer_pool& buffers,
                          std::array<std::string, 3>& heard) {
  try {
    co_await vtr::when_all(serve(loop, listener, buffers), guests(ring, listener, buffers, heard));
  } catch (const vtr::failure& f) { // the listener itself failed, or no memory for a frame
    std::printf("the server failed: %s\n", f.what());
  }
}

} // namespace

int main() {
  vtr::uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  vtr::uring::tcp_listener listener;
  try {
    listener =
        vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  } catch (const vtr::failure& f) {
    std::printf("cannot listen: %s\n", f.what());
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};
  std::array<std::string, 3> heard;
  vtr::exec::run(loop, afternoon(loop, ring, listener, buffers, heard), ring);
  vtr::exec::drain(loop, ring); // the visits that are still being ended
  std::printf("Ada heard: %sGrace heard: %sEdsger heard: %s", heard[0].c_str(), heard[1].c_str(),
              heard[2].c_str());
}
```

<!-- output: examples/async_io_first.out -->
```text
server: greeted
server: greeted
server: greeted
Ada heard: hello, Ada
Grace heard: hello, Grace
Edsger heard: hello, Edsger
```

The conversation is in `greet.hpp`, and it never names io_uring: `S` is whatever stream
the caller has. It says how it ended with a `visit_end`:

<!-- example: examples/greet.hpp#ends -->
```cpp
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace io = vtr::io;

// How a visit ended. `canceled` and `timed_out` let io::within put a limit on it; the
// text of each is describe(), below.
enum class visit_end {
  greeted,
  left_without_a_name,
  name_too_long,
  no_memory,
  stream_failed,
  canceled,
  timed_out
};

// What a code in a read's or a write's result says of the visit.
constexpr visit_end ended_by(io::error e) noexcept {
  if (e == io::error::canceled)
    return visit_end::canceled;
  if (e == io::error::no_buffer_space)
    return visit_end::no_memory;
  return visit_end::stream_failed; // write_all's io_failure: the stream took nothing
}
```

<!-- example: examples/greet.hpp#greet -->
```cpp
inline constexpr std::size_t longest_name = 64;

// Answers one visitor. A connection that fails (a reset, a timeout, a peer gone before the
// end of the stream went out) throws a vtr::failure kind out of the read or the write; the
// caller catches it. The pool's buffers must hold a name, its line end and the answer.
template <io::converted_stream S>
vtr::task<visit_end> greet(S& stream, vtr::buffer_pool& buffers, io::cancel_token stop = {}) {
  vtr::lease got = buffers.try_acquire();
  if (got.empty())
    co_return visit_end::no_memory;
  // The name may come in several reads: read until the line ends.
  std::string_view text;
  while (!text.contains('\n')) {
    if (got.size() > longest_name || got.tailroom() == 0)
      co_return visit_end::name_too_long;
    auto read = co_await stream.read(std::move(got), stop);
    got = std::move(read.buffer);
    if (!read.status)
      co_return ended_by(read.status.error());
    if (*read.status == 0)
      co_return visit_end::left_without_a_name;
    text = {reinterpret_cast<const char*>(got.bytes().data()), got.size()};
  }
  const std::string_view name = text.substr(0, text.find_first_of("\r\n"));
  if (name.size() > longest_name)
    co_return visit_end::name_too_long;

  vtr::lease answer = buffers.try_acquire();
  if (answer.empty() || answer.tailroom() < name.size() + 8)
    co_return visit_end::no_memory;
  answer.append("hello, ");
  answer.append(name);
  answer.append("\n");
  // The whole answer, however many writes the stream takes, then the end of the stream.
  auto sent = co_await io::write_all(stream, std::move(answer), stop, io::flush | io::end);
  if (!sent.status)
    co_return ended_by(sent.status.error());
  co_return visit_end::greeted;
}
```

A read gives back the buffer that it filled, in `read.buffer`, and its byte count in
`read.status`, 0 when the other side has finished sending; `write_all` writes until the
stream has taken all of it, and `io::end` sends the end of the stream with the last bytes.
Nobody calls `close()`: a stream closes when it is destroyed, here at the end of
`welcome`. When the visitor sent more than `greet` read, that close is a reset rather than
an end of stream. The buffers have to hold the longest name with its line end and the
answer; `try_acquire` gives an empty one when memory is out, and `greet` then hangs up at
once rather than wait.

The server takes each visitor into a task of its own (`loop.spawn`), so a visitor who is
slow holds up no other. An accept's refusals are values: `closed` is the listener's end
(`guests` closes it when every visitor has gone, whether they connected or not), and
after any other (no descriptor or no memory free) the loop waits before the next
accept, so that a failure does not turn into a spin. `io::accept_loop` is that loop with
its back-off, for a server of your own.

The buffers come from a `paged_buffer_pool` (`vtr::pools`), the tasks, `when_all` and the
loop from [`executor`](../executor/USAGE.md) and [`coro`](../../core/coro/USAGE.md):
`exec::run` runs the loop, waiting on the ring, until its task has ended, and
`exec::drain` until the tasks it started have. Link `vtr::async-io` and the backend: here
`vtr::uring`, `vtr::executor` and `vtr::pools`, which bring `vtr::coro`.

What it costs: a read or a write takes no frame. It takes an operation slot of the
backend, whose table grows by pages with the load, and a buffer that you give it, 2048
bytes here, which comes back in its result. Each coroutine called is a frame from the
default frame pool, unless the compiler folds it into its caller's: over
`uring::tcp_stream`, `greet` is a frame of 528 bytes with GCC 14 and `write_all` another
of 640; Clang 20 folds `greet` into `welcome` (312 bytes of its 392) and gives `write_all`
328. Out of memory, calling a coroutine throws `vtr::out_of_space`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give each visitor a limit

A visitor who connects and says nothing would hold its task and its connection for ever.
`within` gives any call that takes a cancel token a limit; when the time is up it cancels
the call, and the result says `timed_out` where the call said `canceled`:

<!-- example: examples/async_io_rude.cpp#limit -->
```cpp
// One visit, with 200 ms for the visitor to say its name; a failed connection ends this
// visit only.
vtr::task<void> welcome(vtr::exec::executor& loop, vtr::uring::tcp_stream visitor,
                        vtr::buffer_pool& buffers) {
  try {
    const visit_end end =
        co_await io::within(loop, vtr::time::milliseconds(200),
                            [&](io::cancel_token stop) { return greet(visitor, buffers, stop); });
    std::printf("server: %s\n", describe(end).data());
  } catch (const vtr::failure& f) {
    std::printf("server: the visit failed: %s\n", io::to_string(f.code()).data());
  }
}
```

Four visitors: one polite, one silent, one who leaves without a word, one who resets the
connection in the middle of its name:

<!-- output: examples/async_io_rude.out -->
```text
server: greeted
server: no name in time: hung up
server: the visitor left without a name
server: the visit failed: connection reset
visitor heard: hello, Ada
visitor heard: the server hung up without a word
visitor heard: the server hung up without a word
```

`within` takes the executor's timers, the limit (`vtr::time::milliseconds`, `seconds` and
the rest are in `vtr/time/time.hpp`) and a function that starts the call with the token
it is given. It allocates nothing: it is an awaiter, in `welcome`'s frame. The limit is as
good as the call's answer to its token: `greet` passes `stop` to each read and write, and
a call that ignores it runs to its end.

The result has to be able to say that the time was up, or the call does not compile: a
`bool` or a `std::optional` (false or empty), a `std::expected`, or an enumeration with
values named `canceled` and `timed_out`, as `visit_end` has. `within` turns the call's
`canceled` into `timed_out` when the limit came first, and leaves it `canceled` when the
program's own token asked (`within(loop, limit, stop, call)` takes one).

## Say whether more is coming

Bytes travel cheapest in full packets, and only you know whether the next ones follow at
once. So each write can say it, as its last argument:

| You say | It means | For |
|---|---|---|
| `io::more` | hold it if you like, I'm not done | a header before its body, a line of many |
| `io::write`, or nothing | don't hold it, pass it to the next layer; that is all | the end of an answer |
| `io::flush` | to the wire now, through all layers, waiting for nobody | what somebody waits for while you do something else |

`io::end` beside one of them (`io::flush | io::end`) says that nothing comes after these
bytes. A burglar alarm uses all of it when it tells its watchman what the night was like:

<!-- example: examples/async_io_alarm.cpp#night -->
```cpp
template <io::converted_stream S>
vtr::task<void> report(S& watchman, vtr::buffer_pool& buffers) {
  // The log: the next line follows at once, so each may wait for it.
  static constexpr std::array<std::string_view, 3> log{"22:00 door locked\n", "23:10 lights out\n",
                                                       "02:40 cat in the kitchen\n"};
  for (std::string_view line : log)
    (void)co_await io::write_all(watchman, text(buffers, line), {}, io::more);
  // The end of the log: nothing follows soon. A write that names nothing says io::write.
  (void)co_await io::write_all(watchman, text(buffers, "that was all\n"));

  // Not to be held by anybody, to go with others or for any other reason.
  (void)co_await io::write_all(watchman, text(buffers, "03:15 WINDOW BROKEN\n"), {}, io::flush);

  // The last words, and the end of the stream with them.
  (void)co_await io::write_all(watchman, text(buffers, "good night\n"), {}, io::write | io::end);
}
```

<!-- output: examples/async_io_alarm.out -->
```text
22:00 door locked
23:10 lights out
02:40 cat in the kitchen
that was all
03:15 WINDOW BROKEN
good night
```

`io::more` is a promise. The bytes may stay where they are until you write again without
it, so what follows must not depend on their arrival: read the answer to a question that
you sent with `io::more`, and both sides wait for ever. With `io::write` or nothing that
can't happen, which is why you need not say anything. `io::end` and `shutdown_write` let go
of what was held; `close` doesn't promise it.

A write is done when the stream has taken the bytes, whatever you said: never when they
have arrived. An `io::flush` doesn't tell you either when it met a peer that takes no more
for now; its bytes go as soon as there is room.

These are what a write asks. What a layer makes of them is in its own guide: over
io_uring, for one, the three do the same.

## When it goes wrong

A stream says what happened in two ways, by what the caller can do about it. In the
result, as values:

| You see | When | What to do |
|---|---|---|
| a read of 0 | the other side finished sending | answer what you have, or hang up |
| `canceled` | your token asked for it; under `within`, its limit (the result then says `timed_out`) | end the conversation |
| `no_buffer_space` | no memory, operation slot or submission entry for this operation | refuse at once; never wait for memory |
| `io_failure`, from `write_all` | the stream took none of a write | hang up |

Thrown, all of them a `vtr::failure` (`vtr/core/failure.hpp`):

| Kind | When | What to do |
|---|---|---|
| `vtr::connection_failure` | reset, aborted, timed out, unreachable | the connection is gone: close it, go on with the next |
| `vtr::state_conflict` (`not_connected`) | the peer reset before the end of your stream went out | the same |
| `vtr::state_conflict` (`closed`) | an operation on a stream you closed, or a write after the end you sent | a bug in the caller |
| `vtr::invalid_argument` | a read into a full buffer; a way to write that the kernel lacks | a bug in the caller, or an old kernel |
| `vtr::io_failure` | the kernel or the device failed | log it; the stream is not usable |

Catch them around the whole conversation, as `welcome` does, not around each read: one
visitor's failure ends its own visit and not the server. An accept that the kernel fails
throws `io_failure` too, out of `serve`; the first program catches it around the whole
afternoon.

Every stream of the backends throws so. The old form, which gives every code in the
result, is kept for code written before (`io::legacy_stream`, the simulator's
`legacy::stream`): `greet` takes `io::converted_stream`, which refuses it, rather than
`io::byte_stream`, which would take it and read a reset there as no memory.

## Testing your program

`io::testing::scripted_stream` is a stream that does what the test says, one step at a
time: it hands over the bytes the test feeds, holds each write until the test takes part
or all of it, and fails when told to. Nothing runs between steps but what `poll()`
resumes. In the test, `stream` is `io::testing::scripted_stream<>`
(`vtr/io/testing/scripted_stream.hpp`), `visit` a task that runs `greet` and keeps the
text of how it ended, and `check` prints `ok` or `FAILED`:

<!-- example: examples/async_io_greet_test.cpp#pieces -->
```cpp
{
  stream s;
  std::string_view end;
  if (!vtr::start_detached(visit(s, buffers, end)))
    return 1;
  s.feed("Ad"); // the name in two pieces
  s.poll();
  s.feed("a\n");
  s.poll();
  check(s.pending_bytes() == "hello, Ada\n", "the answer waits to be written");
  s.complete_write(4); // the stream takes 4 bytes; write_all writes the rest
  s.poll();
  check(s.pending_bytes() == "o, Ada\n", "write_all goes on with the rest");
  check(s.pending_mode() == (io::flush | io::end),
        "the end of the stream rides with the last bytes");
  s.complete_write();
  s.poll();
  check(end == "greeted" && s.wire() == "hello, Ada\n", "greeted");
}
```

<!-- output: examples/async_io_greet_test.out -->
```text
ok: the answer waits to be written
ok: write_all goes on with the rest
ok: the end of the stream rides with the last bytes
ok: greeted
ok: a visitor who leaves
ok: a reset
```

For many connections, lost packets and a clock that jumps, run the same `greet` on the
[simulator](../simulation/USAGE.md)'s streams. To check a stream of your own, run the
contract suites in `vtr/io/testing/` against it (the README's "Implementations").

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A protocol written for `io::byte_stream` runs wherever a stream implements the concept:
io_uring, the native stack and the simulator, each of which passes the same contract
suite. What a protocol does with bytes is still mostly by hand: lines, text and constant
replies, and a server's accept loop is a policy of five members or a loop of your own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `text = {reinterpret_cast<const char*>(got.bytes().data()), got.size()};` breaks 1: what
  came in is bytes, and text is made of them by hand. Wanted: `got.text()`.
- `while (!text.contains('\n')) {` breaks 4: a line is read by hand, with its own limit;
  `io::reader` reads lines over the prototype `io::stream`, which a `byte_stream` becomes
  only through `byte_stream_as_stream` and a buffer source. Wanted:
  `auto name = co_await io::read_line(stream, buffers, longest_name, stop);`.
- `answer.append("hello, ");` breaks 1: a reply of three pieces takes a buffer from the
  pool, a check that it is large enough, and three appends. Wanted:
  `co_await io::write_text(stream, buffers, "hello, ", name, "\n");`.
- `co_return ended_by(read.status.error());` breaks 2: the codes that a read and a write
  give as values are known only from the concept's comment; their type says any
  `io::error`. Wanted: a result whose type holds only its values.
- `co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});` breaks 1:
  a server writes its accept loop's back-off by hand, or gives `io::accept_loop` a policy
  of five members. Wanted: `co_await io::accept_each(listener, loop, welcome)`.
- `vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});`
  breaks 1: IPv6 has `ipv6_address::loopback()`, IPv4 has none. Wanted:
  `io::ipv4_address::loopback()`.
