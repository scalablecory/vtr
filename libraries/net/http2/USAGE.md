# http2: one handler, served over HTTP/2 beside HTTP/1.1

A page that asks a device for twenty things at once should not wait for twenty
connections, and a large download should not hold back a small question behind it. HTTP/2
carries many requests on one connection, each a stream with its own flow control. This
library is HTTP/2 (RFC 9113, with HPACK and RFC 9218's priorities) for a server and a
client, over any byte stream, and it takes the handler that [`http`](../http/USAGE.md)
takes: the same object answers both versions, its bodies read and written in pieces.

**On an ordinary computer, look elsewhere first.** [nghttp2](https://nghttp2.org/) is the
HTTP/2 library most servers and curl use, with years of outside use; nginx or a proxy in
front of a program speaks HTTP/2 to browsers over TLS while the program speaks HTTP/1.1.
None was compared here. This library is cleartext only ("h2c", with prior knowledge),
and browsers speak HTTP/2 only over TLS, which the composition adds
(`platforms/web-host`). Take it where its rivals cannot go: the same server in an image
with no operating system, one core, every buffer from a pool you give it, and one handler
for both versions.

## A first program

A weather station's reading and its log, served over HTTP/2 on one port and HTTP/1.1 on
another, on io_uring's sockets:

<!-- example: examples/http2_first.cpp -->
```cpp
// A weather station (station.hpp) served over HTTP/2 and HTTP/1.1 at once, one handler for
// both, on io_uring's sockets. HTTP/2 is cleartext with prior knowledge (h2c): a client
// that knows the port speaks it. Usage: http2_first [H2_PORT [H1_PORT]] (0: any free one);
// ends with Ctrl-C. Try: curl --http2-prior-knowledge http://127.0.0.1:8082/reading
#include "station.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

int main(int argc, char** argv) {
  std::uint16_t ports[2] = {8082, 8080}; // HTTP/2, HTTP/1.1
  for (int i = 1; i < argc && i <= 2; ++i) {
    const char* end = argv[i] + std::strlen(argv[i]);
    const auto [last, ec] = std::from_chars(argv[i], end, ports[i - 1]);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[i]);
      return 1;
    }
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  const auto loopback = vtr::io::ipv4_address::from_octets(127, 0, 0, 1);
  auto h2 = vtr::uring::legacy::listen(ring, {loopback, ports[0]});
  auto h1 = vtr::uring::legacy::listen(ring, {loopback, ports[1]});
  if (!h2 || !h1) {
    std::println(stderr, "cannot listen on ports {} and {}", ports[0], ports[1]);
    return 1;
  }
  std::println("h2c://127.0.0.1:{} http://127.0.0.1:{}", h2->local_endpoint().port(),
               h1->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  // One pair of pools for both versions: a connection's input and output buffers (a
  // frame longer than one is taken in pieces), and a response's pieces.
  vtr::paged_buffer_pool<> connections{16384};
  vtr::paged_buffer_pool<> answers{4096};
  station handler;
  vtr::io::cancel_source stop;
  constexpr unsigned most = 32; // connections of each version at once

  const vtr::http::server_config h1_config;
  vtr::http::server_stats h1_stats;
  executor.spawn(vtr::http::serve(*h1, executor, executor, connections, answers, handler, h1_config,
                                  h1_stats, most, stop.token()));

  vtr::http2::server_config h2_config; // 100 streams a connection
  // A head within 10 s of its first octet, as HTTP/1.1's; with its body 40 s: none unless set.
  h2_config.head_timeout = vtr::time::seconds(10);
  h2_config.request_timeout = vtr::time::seconds(40);
  // A response held back by a closed window for 30 s, as HTTP/1.1's write_timeout: reset.
  h2_config.window_timeout = vtr::time::seconds(30);
  vtr::http2::server_stats h2_stats;
  vtr::exec::run(executor,
                 vtr::http2::serve(*h2, executor, executor, connections, answers, handler,
                                   h2_config, h2_stats, most, stop.token()),
                 ring);
  // serve() returns only when it cannot go on: its config is not valid, or accept failed.
  std::println(stderr, "the HTTP/2 server stopped");
  return 1;
}
```

The handler both servers call. It is `http`'s streaming kind, so `Body` and `Out` are
each server's own types, and the log is written a row at a time as the client takes it:

<!-- example: examples/station.hpp#station -->
```cpp
struct station {
  static constexpr std::uint64_t most_rows = 1'000'000; // a stranger chooses the number

  // The number after "/log?rows=" in `target`, if it is one.
  static std::optional<std::uint64_t> rows_asked(std::string_view target) {
    constexpr std::string_view prefix = "/log?rows=";
    if (!target.starts_with(prefix))
      return std::nullopt;
    const std::string_view digits = target.substr(prefix.size());
    std::uint64_t rows = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), rows);
    if (ec != std::errc{} || end != digits.data() + digits.size() || rows > most_rows)
      return std::nullopt;
    return rows;
  }

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const bool head = request.method == "HEAD"; // the fields alone: the server drops a body
    if (!head && request.method != "GET") {
      out.status = 405;
      (void)out.add_field("allow", "GET, HEAD"); // false only for a name or value HTTP refuses
      co_return;
    }
    if (request.target == "/reading") {
      // False: the client reset the stream or went, or no memory was left for the response.
      (void)co_await out.write("21.4 C, 48 %, 1013 hPa\n");
      co_return;
    }
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    if (!rows) {
      out.status = 404;
      (void)co_await out.write("ask for /reading or /log?rows=N, N up to 1000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    if (head)
      co_return;
    for (std::uint64_t row = 0; row < *rows; ++row) {
      char line[48];
      const int n = std::snprintf(
          line, sizeof line, "%llu,%llu.%llu\n", static_cast<unsigned long long>(row),
          static_cast<unsigned long long>(15 + row % 10), static_cast<unsigned long long>(row % 7));
      // Waits while the server holds more of this response than it lets wait (the client's
      // flow control holds it back); false once the client has reset the stream or gone,
      // has taken nothing for `write_timeout`, or no memory was left for the response.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        co_return;
    }
  }
};
```

Asked with curl, which speaks HTTP/2 to a port it is told to (`--http2-prior-knowledge`):

<!-- output: examples/http2_first.out -->
```text
HTTP/2 GET /reading
  21.4 C, 48 %, 1013 hPa
  2 200 text/plain; charset=utf-8 23 bytes
HTTP/2 GET /log?rows=3
  0,15.0
  1,16.1
  2,17.2
  2 200 text/csv 21 bytes
GET /log?rows=100000, by each version
  2 200 text/csv 1088890 bytes
  1.1 200 text/csv 1088890 bytes
  the same bytes: yes
GET /log?rows=1000000 and /reading at once, on one HTTP/2 connection
  the reading ended first: yes
  connections opened: 1
HTTP/2 GET /log?rows=many
  404
HTTP/2 POST /reading
  405 allow: GET, HEAD
HTTP/1.1 GET /reading at the HTTP/2 port
  curl exit 1, status 000
```

The same log comes back byte for byte from both versions. On one HTTP/2 connection the
reading, asked together with the log of a million rows, ends first: each stream has its
own window, and the server sends from the streams that have something to send. A client
that does not know the port speaks HTTP/1.1 to it, and the server answers with its
SETTINGS and a GOAWAY (`PROTOCOL_ERROR`) and closes, which curl reads as no HTTP at all:
there is no upgrade from HTTP/1.1 (RFC 9113 removed it), so a program that wants both
versions on one port chooses by TLS's ALPN, as `platforms/web-host` does.

What a handler writes goes to the client when the handler next waits for something, a
timer or a database: it needs no flush. So an event stream is a loop that waits for an
event and writes it. A long computation right after a write comes before the bytes; for
that there is `out.write(piece, io::flush)`, which waits until they have left.

With the first bytes the response has begun. From there on its status stands, a throw
resets the stream instead of giving the client a 500, and the client was told no length
unless the handler had set `out.content_length`. A handler that may still fail does that
part before its first write. One that writes and returns without waiting is answered
whole, with its length.

What it costs: each connection holds a buffer of `connections` for its input for its life
and one for its output while it has something to write, and each stream with a body up to
five more while its handler runs, with no limit for a connection of streaming handlers. A
streamed response holds two of `answers`: one being sent, one being filled. A connection's
state (100 streams' slots, the decoded fields' room, the streams it reset) is 109,168
bytes with GCC 14 for this program, in the connection's coroutine frame, which comes from
the heap; the HPACK table the client fills grows on the heap beside it, up to 4096 octets.
A pool that is empty is answered at once: a streamed response whose write finds no buffer
of `answers` is answered 503 when its head has not gone out, and reset after it (below).

Link `vtr::http2` and `vtr::http`, and for the program as it stands `vtr::uring`,
`vtr::executor` and `vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write into the response's own buffer

`out.write(text)` copies the text. A handler that makes its bytes itself can ask for the
buffer instead, a **room**, and fill parts of it, its **slices**, in any order. The order
in which they are written is the order of the page. A response that has rooms is an
`http::room_stream`, and `co_await out.send_room()` gives one:

<!-- example: examples/rooms.hpp#sketch -->
```cpp
// Two halves of one buffer. The order of the writes is the order of the page.
vtr::task<void> sketch(http::room_stream auto& out) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return; // the response has ended or failed: nothing to say
  fill(buf.slice(6, 6), "first ");
  fill(buf.slice(0, 6), "second");
  out.write(buf.slice(6, 6), io::more);
  out.write(buf.slice(0, 6), io::flush); // the client reads "first second"
  buf.consume(12);
}
```

`io::more`, the default, says that more comes: the bytes may wait for it, at most until
the handler next waits for something. `io::flush` lets them go then even if others are
ready with more. Neither sends while the handler computes. Before a long computation,
await `out.flush()`, which returns when all that is written has left:
`out.write(buf.slice(0, 6)); co_await out.flush(); compute();`. `consume` says that these
bytes are done with, and the next slice begins behind them. Without it a second
`buf.slice(0, 6)` ends the program at that line, the first time it runs: it would write
over the page's own text.

A client that shuts its window keeps what waits for it: up to four buffers for a response,
and one more for each further task that writes, so 64 KiB or more with buffers of 16 KiB,
also after the handler has returned. `server_config::window_timeout` ends that; it has no
default, and the program below sets it.

One room holds many small pieces:

<!-- example: examples/rooms.hpp#lines -->
```cpp
// Many lines from one buffer, and another buffer when it is used up.
vtr::task<void> lines(http::room_stream auto& out, int count) {
  constexpr std::size_t longest = 32;
  http::room buf;
  for (int i = 1; i <= count; ++i) {
    if (buf.size() < longest && !(buf = co_await out.send_room()))
      co_return;
    http::slice line = buf.slice(0, longest);
    const int n =
        std::snprintf(reinterpret_cast<char*>(line.bytes().data()), longest, "line %d\n", i);
    const auto size = static_cast<std::size_t>(n);
    out.write(std::move(line).first(size), io::write); // only what was filled
    buf.consume(size);
  }
}
```

`first(size)` cuts the slice to what was filled. **Without it the client gets the rest of
the slice too: whatever the buffer held before, perhaps another client's page.** A Debug
build stops at such a write.

A slice can also be lent to a read, so parts of a file come from the disk at once, each
into its place. A part is written when all in front of it are there:

<!-- example: examples/rooms.hpp#file -->
```cpp
// A file on the disk, read in blocks. Its last bytes, fewer than a block, are in `tail`.
struct disk_file {
  vtr::uring::block_file blocks;
  std::string tail;
  [[nodiscard]] std::uint64_t in_blocks() const {
    return blocks.geometry().block_count * blocks.geometry().block_size;
  }
};

// Writes three parts of a file in their order, whichever is read first.
template <class Out>
struct in_order {
  Out& out;
  std::array<std::optional<http::slice>, 3> there{};
  std::size_t next = 0;

  void done(std::size_t i, http::slice&& part, std::size_t wanted, std::size_t got) {
    if (got != wanted)
      return out.abort(); // a hole in the file: the client must see that it is cut
    there[i] = std::move(part).first(got);
    for (; next < there.size() && there[next]; ++next)
      out.write(std::move(*there[next]));
  }
};

template <class Out>
vtr::task<void> read_part(in_order<Out>& to, std::size_t i, http::slice into, disk_file& from,
                          std::uint64_t at) {
  const std::uint64_t size = from.in_blocks();
  const std::size_t wanted = std::min<std::uint64_t>(into.size(), size - std::min(at, size));
  std::size_t got = 0;
  if (wanted != 0) {
    const std::uint32_t block = from.blocks.geometry().block_size;
    // The read has the slice's memory until it ends, also when the client leaves meanwhile.
    const auto read = co_await from.blocks.read_blocks(
        at / block, static_cast<std::uint32_t>(wanted / block), into.lease());
    if (read.status)
      got = read.buffer.size();
  }
  to.done(i, std::move(into), wanted, got);
}

template <http::room_stream Out>
vtr::task<void> send_file(Out& out, disk_file& file) {
  out.content_type = "application/octet-stream";
  out.content_length = file.in_blocks() + file.tail.size(); // so a part forgotten is found
  for (std::uint64_t at = 0; at < file.in_blocks();) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    const std::uint32_t block = file.blocks.geometry().block_size;
    const std::size_t part = buf.size() / 3 / block * block;
    in_order<Out> parts{out};
    co_await vtr::when_all(read_part(parts, 0, buf.slice(0, part), file, at),
                           read_part(parts, 1, buf.slice(part, part), file, at + part),
                           read_part(parts, 2, buf.slice(2 * part, part), file, at + 2 * part));
    at += 3 * part;
  }
  (void)co_await out.write(file.tail);
}
```

Three things to know:

- Ask for the room after the event that it is for. A handler that holds one while it waits
  for news holds a buffer for each quiet client.
- When the client is slow, `send_room()` waits while four buffers are on their way. An
  empty room means that nobody reads any further (the client has gone, it asked with HEAD,
  or the response has failed): return. For files,
  give the server a pool of 16 KiB buffers: four of 4 KiB are soon empty on a long line.
- Say `out.content_length` where the size is known. A slice that was forgotten then fails
  the response, instead of ending it as a shorter one that looks whole.

The handler that serves the three. Its `stream` asks for a response with rooms, which
HTTP/2 and HTTP/1.1 give. HTTP/3's has none: a handler served there too has a second
`stream`, whose last parameter is `http::plain_stream auto& out`.

When memory is refused, a handler's own coroutine ends with a 500, and so does a part of
it. When it is the connection's own, the connection ends and the client gets no answer.

<!-- example: examples/rooms.hpp#pages -->
```cpp
struct pages {
  disk_file& file;

  // For HTTP/2 and HTTP/1.1, whose responses give rooms.
  vtr::task<void> stream(const http::request_head& request, auto&, http::room_stream auto& out) {
    if (request.target == "/sketch") {
      co_await sketch(out);
    } else if (request.target == "/lines") {
      co_await lines(out, 10'000);
    } else if (request.target == "/file") {
      co_await send_file(out, file);
    } else {
      out.status = 404;
      (void)co_await out.write("ask for /sketch, /lines or /file\n");
    }
  }
};
```

`http2_rooms [FILE]` is the whole program (`examples/http2_rooms.cpp`), on this library's
server: `web-server` doesn't take a program's own streaming handler. Asked with curl:

<!-- output: examples/http2_rooms.out -->
```text
GET /sketch
  first second
GET /lines
  10000 lines, in order: yes
GET /file
  1000123 bytes, the file's: yes
GET /file eight times at once, on one connection
  the file's bytes: 8 of 8
GET /other
  ask for /sketch, /lines or /file
GET /sketch over HTTP/1.1
  Content-Length: 12: first second
GET /file over HTTP/1.1
  1000123 bytes, the file's: yes
```

## Ask several things on one connection

This library's client sends a batch of requests on one connection, as many at once as the
server allows up to its own 16 slots (`http2::client`'s third argument,
`connection_storage<16>`), and collects each answer. Here it asks the station's handler
over a simulated connection whose clock is virtual, which is also how a program tests its
handler; over io_uring the stream is a connected socket instead. A request is a GET unless
its `method` says otherwise. The whole test:

<!-- example: examples/http2_test.cpp -->
```cpp
// A test of station.hpp's handler over HTTP/2 without a network or a real clock: this
// library's client asks the server over a simulated connection on virtual time, several
// requests on one connection at once.
#include "station.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <print>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace {

namespace http2 = vtr::http2;
using station_client = http2::client<vtr::sim::legacy::stream, vtr::exec::executor>;

// A simulated network and clock, the server's memory and settings, and the handler.
struct bench {
  vtr::sim::world world;
  vtr::sim::io_backend network{world};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{16384}; // the server's: a longer frame comes in pieces
  vtr::paged_buffer_pool<> client_buffers{16384 + 9}; // a whole frame and its header
  vtr::paged_buffer_pool<> answers{4096};
  http2::server_config config;
  http2::server_stats stats;
  station handler;
  vtr::io::cancel_source stop; // ends the server's connections

  // Runs the executor and the simulated world until `done` holds, or until nothing is
  // left to happen; false then.
  template <class Done>
  bool run_until(Done done) {
    while (!done()) {
      bool moved = executor.fire_timers() > 0;
      moved |= executor.run_ready(64) > 0;
      moved |= world.poll();
      if (moved)
        continue;
      const vtr::time::instant next = std::min(executor.next_timer(), world.next_event());
      if (next == vtr::time::instant::max())
        return false;
      world.wait(next);
    }
    return true;
  }
};

const char* said(http2::outcome result) {
  switch (result) {
  case http2::outcome::pending:
    return "pending";
  case http2::outcome::complete:
    return "complete";
  case http2::outcome::reset:
    return "reset";
  case http2::outcome::refused:
    return "refused";
  case http2::outcome::too_large:
    return "too large";
  case http2::outcome::failed:
    return "failed";
  }
  return "?";
}

// Asks four things at once on one connection, then asks again after the server stopped.
vtr::task<void> ask(bench& b, bool& done) {
  auto [ours, server] = vtr::sim::legacy::make_stream_pair(b.network);
  b.executor.spawn(http2::serve_connection(std::move(server), b.executor, b.buffers, b.answers,
                                           b.handler, b.config, b.stats, b.stop.token()));
  const http2::client_config config;
  http2::client_stats stats;
  station_client client(ours, b.executor, b.client_buffers, config, stats);

  constexpr std::array<std::string_view, 4> paths = {"/reading", "/log?rows=3", "/log?rows=100000",
                                                     "/weather"};
  std::array<http2::client_request, paths.size()> requests;
  std::array<http2::client_response, paths.size()> responses;
  std::vector<std::byte> room(paths.size() * 65536); // each body's, 64 KiB
  vtr::alloc::page_supply memory;
  vtr::alloc::arena fields{memory}; // the responses' fields, kept until released
  for (std::size_t i = 0; i < paths.size(); ++i) {
    requests[i].authority = "station.local";
    requests[i].path = paths[i];
    responses[i].body_storage = std::span(room).subspan(i * 65536, 65536);
    responses[i].arena = &fields;
  }
  const bool whole = co_await client.exchange(requests, responses);
  std::println("one exchange of {} requests: {}", paths.size(), whole ? "done" : "failed");
  for (std::size_t i = 0; i < paths.size(); ++i) {
    const http2::client_response& r = responses[i];
    const std::string_view body(reinterpret_cast<const char*>(r.body_storage.data()),
                                std::min<std::size_t>(r.body_size, 24));
    std::println("  {}: {} {}, {} bytes{}, first: \"{}\"", paths[i], said(r.result), r.status,
                 r.body_size, r.truncated ? " (more than its room)" : "",
                 body.substr(0, body.find('\n')));
  }

  b.stop.request_cancel(); // the server says GOAWAY: no new streams
  fields.release();
  responses[0] = {};
  responses[0].body_storage = std::span(room).first(65536);
  responses[0].arena = &fields;
  const bool again =
      co_await client.exchange(std::span(requests).first(1), std::span(responses).first(1));
  std::println("after the server stopped: {}, {}", again ? "done" : "failed",
               said(responses[0].result));
  co_await client.close();
  done = true;
}

} // namespace

int main() {
  bench b;
  bool done = false;
  b.executor.spawn(ask(b, done));
  if (!b.run_until([&] { return done; })) {
    std::println("the test did not end");
    return 1;
  }
  if (!b.run_until([&] { return b.executor.stats().live_tasks == 0; })) {
    std::println("a connection did not end");
    return 1;
  }
  std::println("server: {} requests", b.stats.requests);
}
```

It asks four things in one exchange, each response into storage of its own, then asks
again after the server stopped:

<!-- output: examples/http2_test.out -->
```text
one exchange of 4 requests: done
  /reading: complete 200, 23 bytes, first: "21.4 C, 48 %, 1013 hPa"
  /log?rows=3: complete 200, 21 bytes, first: "0,15.0"
  /log?rows=100000: complete 200, 65536 bytes (more than its room), first: "0,15.0"
  /weather: complete 404, 49 bytes, first: "ask for /reading or /log"
after the server stopped: done, refused
server: 4 requests
```

The log of 100000 rows is 1088890 bytes; its storage took the first 65536 and the client
threw the rest away. After the server's GOAWAY the request is `refused`, which
says it was not processed and may be sent again on a new connection. The client's buffers
hold a whole frame and its header (`max_frame_size` plus 9 octets), where the server's
take a longer frame in pieces. The test links `vtr::http2`, `vtr::http`, `vtr::executor`,
`vtr::pools`, `vtr::arena` and `vtr::simulation`, which gives the world and the streams.

## When it goes wrong

The server answers what it can tell from the frames before or without the handler
(`server_config` holds the settings named, `limits` among them):

| What the client did | What it gets | Counted in `server_stats` |
|---|---|---|
| sent a body over `limits.max_body` (`http`'s default unless set) | 413, if the response has not started | `body_too_large` |
| sent fields over `max_header_list_size` (16384 octets), or more than 100 | 431 | `too_large` |
| stopped sending a body while a streaming handler waits in a read, for `read_timeout` | 408, if the response has not started | `timeouts` |
| sent nothing for `read_timeout` while no handler runs (`idle_timeout` with no stream open) | GOAWAY, the connection closes | `timeouts` |
| kept a request arriving past `request_timeout` (none unless set: the example sets it) | 408, if the response has not started | `request_timeouts` |
| sent a head, or its first settings, in pieces for longer than `head_timeout` (none unless set: the example sets it) | GOAWAY, the connection closes | `timeouts` |
| kept a stream's window closed, no DATA of its response sent for `window_timeout` (none unless set: the example sets it) | RST_STREAM CANCEL; the connection's other streams go on | `window_timeouts` |
| asked a buffered handler when no response buffer or arena memory was left | 503, or the connection closes when no output buffer is left | `no_response_buffer`, `arena_refusals`, `no_buffer` |
| met a streaming handler whose write found no buffer of `answers` | 503 once the handler returns, if the response has not started; after it, RST_STREAM INTERNAL_ERROR at once | `no_response_buffer` |
| opened a stream past the 100 slots, or within them while handlers of streams it reset still run after 100 ms | RST_STREAM REFUSED_STREAM: safe to retry | `stats.protocol` (`streams_refused`), `refused_no_slot` |
| still had some of a streamed response to come `write_timeout` after the server's stop | RST_STREAM CANCEL | `stop_timeouts` |
| opened a stream after the server's stop, before its final GOAWAY | RST_STREAM REFUSED_STREAM: safe to retry | `refused_stopping` |
| sent a buffered handler's body past `max_request_buffers` (a streaming handler's bodies are not counted: each holds at most five buffers, the connection at most its streams' five each) | RST_STREAM REFUSED_STREAM | `refused_no_buffer` |
| sent a streaming handler's body when no buffer was left | 503, or the stream is reset after its head | `refused_no_buffer` |
| reset its stream | the handler's body read fails (`connection_reset`), its answer is dropped | |
| broke the protocol (a bad frame, a field block over 16384 octets) | GOAWAY with the error, the connection closes | `stats.protocol` |
| sent too many resets, pings, settings or empty frames | GOAWAY ENHANCE_YOUR_CALM | `stats.protocol` |
| met a handler that threw | 500 before the head went out; after it, RST_STREAM INTERNAL_ERROR | `handler_failures` |

The client says what became of each request in `client_response::result`; `pending`, the
value it starts with, is left only when `exchange` refused to begin:

| `result` | It means |
|---|---|
| `complete` | the whole response arrived; `truncated` when the body was longer than its storage |
| `refused` | the server did not process it (REFUSED_STREAM, or above its GOAWAY): safe to send again |
| `reset` | the server reset the stream (`code`), or the response was malformed |
| `too_large` | the response's fields were over the limit, or its arena refused them |
| `failed` | the connection failed while it was pending, or the request itself could not go (64 fields or more, a Host that disagrees with its `authority`) |

`exchange()` returns false when the connection failed, when there are fewer responses than
requests, when its config is not valid, and when the client's buffers are missing or under
`max_frame_size` plus 9 octets (then every response stays `pending`). A response whose
body did not fit its storage is `complete` with `truncated` set: the rest was read and
thrown away. The client has no deadline for a whole exchange: a server that sends a frame
before each `read_timeout` keeps it waiting.

Four holds a client can take that the defaults do not end. Without `head_timeout`, a
client that sends a head an octet at a time keeps its connection. Without
`request_timeout`, a client that keeps a request arriving, a frame before each
`read_timeout`, holds its stream as long as it likes; the example sets both. Without
`window_timeout`, a client that never reopens a stream's window holds the response waiting
for it; the example sets one, and past it the stream is reset. It bounds a wait with no
DATA sent, not the whole response, so a download of any size whose window keeps reopening
goes on, and so does one whose client reopens it by a few octets just inside each
deadline. And while DATA that a peer sent before it acknowledged the server's SETTINGS
does not fit its stream's buffers, the connection reads nothing more, and its other
streams wait up to `read_timeout`.

## Testing your program

The exchange above is a test of the station's handler: no network, no real clock, and
each answer checked from what it prints (`http2_test_runs` compares it with the file). A
handler's own refusals, a slow reader or a reset are driven the same way; the library's
own tests do it frame by frame (`tests/README.md`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The server is the strong half: strict framing and field checks against RFC 9113,
h2spec's cases, flow control that holds back a slow reader's stream and not its
neighbours, abuse budgets, and the same handler as HTTP/1.1. The client gathers whole
bodies into storage the caller sizes, so it cannot read a body larger than its memory.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::http2::serve(*h2, executor, executor, connections, answers, handler, h2_config,`
  breaks 1: as `http`'s, ten arguments and two pools for a server. Wanted:
  `http2::serve(listener, handler)`, the rest defaulted.
- `executor.spawn(vtr::http::serve(*h1, executor, executor, connections, answers, handler, h1_config,`
  breaks 1: serving both versions is two servers on two ports, written out twice; on one
  port, over TLS and chosen by ALPN, it is `platforms/web-host`'s work, not a call of a
  library. Wanted: one call that serves both, given a TLS listener.
- `std::vector<std::byte> room(paths.size() * 65536); // each body's, 64 KiB` breaks 4:
  the client gathers each body whole into storage the caller sizes in advance; a longer
  one is cut, its rest read and thrown away. Wanted: a response body read in pieces, as
  `http::client::read` does.
- `vtr::paged_buffer_pool<> client_buffers{16384 + 9}; // a whole frame and its header`
  breaks 5: the client needs buffers a frame header larger than the server's, or
  `exchange` fails at once with every response pending and nothing that says why. Wanted:
  the client taking frames in pieces as the server does, or a failure that says why.
- `const char* said(http2::outcome result) {` breaks 2: an outcome has no text of its
  own, so each program writes the switch. Wanted: `to_string(outcome)`.
