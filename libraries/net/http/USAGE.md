# http: HTTP/1.1 servers and clients whose bodies stream

A device on the network takes uploads that are larger than its memory, sends reports that
are larger still, and asks other machines for theirs. Each byte of a body should be read
when it arrives and written when the other side can take it, and a client that sends
slowly, too much or twice the length should cost a bounded time and a bounded buffer. This
library is HTTP/1.1 for that: a server and a client whose bodies come and go in pieces,
with the peer's speed as the pace, over any byte stream (io_uring's sockets, the in-tree
TCP stack of an image with no operating system, a simulated connection in a test).

**On an ordinary computer, look elsewhere first.** [Boost.Beast](https://github.com/boostorg/beast)
is HTTP/1.1 on Asio with years of outside use; [cpp-httplib](https://github.com/yhirose/cpp-httplib)
is one header for a small tool; nginx in front of a program does TLS, HTTP/2 and limits
per client, which this library does not. None was installed here, so none was measured.
Take this one where it has no rival: the same server code on Linux and in an image that
boots without an operating system, on one core, with every buffer from a pool you give it.
For routes, JSON and pages, [`web`](../web/README.md) is built on it.

## A first program

A server that counts the lines and words of any text sent to it. The handler is a
coroutine called once the request's head is in; it reads the body in pieces and writes the
answer:

<!-- example: examples/word_counter.hpp -->
```cpp
// The handler of http_first.cpp and http_count_test.cpp: counts the lines and words of a
// text POSTed to /count as it arrives, so that no text is held whole.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>

struct word_counter {
  // Called for each request once its head is in; `body` gives the text in pieces as the
  // client sends it, `out` takes the answer.
  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body& body, Out& out) {
    if (request.method != "POST" || request.target != "/count") {
      out.status = 404;
      (void)co_await out.write("POST a text to /count\n"); // false: the client is gone
      co_return;
    }
    std::uint64_t bytes = 0, lines = 0, words = 0;
    bool in_word = false;
    for (;;) {
      auto piece = co_await body.read(); // borrowed until the next read
      if (!piece)
        co_return; // too large, too slow or cut off: the server answers 413, 408 or 400
      if (piece->empty())
        break; // the end of the text
      bytes += piece->size();
      for (std::byte b : *piece) {
        const char c = static_cast<char>(b);
        lines += c == '\n';
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        words += !space && !in_word;
        in_word = !space;
      }
    }
    char answer[96];
    const int n = std::snprintf(answer, sizeof answer, "%llu lines, %llu words, %llu bytes\n",
                                static_cast<unsigned long long>(lines),
                                static_cast<unsigned long long>(words),
                                static_cast<unsigned long long>(bytes));
    (void)co_await out.write(std::string_view(answer, static_cast<std::size_t>(n)));
  }
};
```

The program serves it on io_uring's sockets:

<!-- example: examples/http_first.cpp -->
```cpp
// Counts the lines and words of a text sent to it, however large: the text is read as it
// arrives and never held whole (word_counter.hpp). Serves on 127.0.0.1, port 8080 or the
// one given; ends with Ctrl-C. Try: curl --data-binary @book.txt http://127.0.0.1:8080/count
#include "word_counter.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1 &&
      std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), port).ec != std::errc{}) {
    std::println(stderr, "{} is no port", argv[1]);
    return 1;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/count", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384}; // a connection's buffer: its head, then its body
  vtr::paged_buffer_pool<> answers{4096};   // a response's
  vtr::http::server_config config;
  config.limits.max_body = 1ull << 30; // a text of up to 1 GiB; 64 KiB unless said
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  word_counter counter;
  constexpr unsigned connections = 64; // at once; the next one is answered 503
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, counter, config,
                                  stats, connections, stop.token()),
                 ring);
}
```

Here it is asked as `curl --data-binary @file http://127.0.0.1:8080/count` would ask it:

<!-- output: examples/http_first.out -->
```text
POST /count (a poem of 5 lines)
  200 5 lines, 14 words, 72 bytes
POST /count (a text of 100 MiB, sent as it is made)
  200 2438400 lines, 24384000 words, 104851200 bytes
  the server's memory at its peak: under 16 MiB: yes
GET /count
  404 POST a text to /count
```

The 100 MiB came in chunks of the client's choosing and went through a buffer of 16 KiB:
the server never held the text. When the handler reads slowly, the server reads slowly,
and TCP holds the client back. `limits.max_body` bounds a body the server reads for you as
well as one you read: it is 64 KiB unless set, and a longer one is answered 413.

What it costs: each connection takes one buffer of `requests` for as long as it lives,
each response a buffer of `answers` at a time. Coroutine frames come from the default
pool: with GCC 14 the first streamed request takes 14 frames, the largest 1104 bytes, and
each further one 8; with Clang 20 at `-O2` they are all inside the connection's one
frame (the README's "Ownership, cancellation, allocation"). A pool that is empty answers
503 at once; nothing waits for a buffer.

Link `vtr::http`, and for the program as it stands `vtr::uring`, `vtr::executor` and
`vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send an answer too large to hold

A report of a million rows is 21263890 bytes. The handler writes it a row at a time; each
`write` that fills a buffer waits until the buffer has gone out, and says false once the
client has gone:

<!-- example: examples/http_report.cpp#report -->
```cpp
// The number after `rows=` in a target such as "/report?rows=20", if it is one.
std::optional<std::uint64_t> rows_asked(std::string_view target) {
  constexpr std::string_view prefix = "/report?rows=";
  if (!target.starts_with(prefix))
    return std::nullopt;
  const std::string_view digits = target.substr(prefix.size());
  std::uint64_t rows = 0;
  const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), rows);
  if (ec != std::errc{} || end != digits.data() + digits.size())
    return std::nullopt;
  return rows;
}

struct report {
  static constexpr std::uint64_t most_rows = 10'000'000; // about 300 MB: a stranger chooses

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    if (request.method != "GET" || !rows || *rows > most_rows) {
      out.status = 400;
      (void)co_await out.write("ask for /report?rows=N, N up to 10000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    std::uint64_t sent = 0;
    for (; sent < *rows; ++sent) {
      char line[64];
      const int n = std::snprintf(line, sizeof line, "%llu,sensor-%llu,%llu.%llu\n",
                                  static_cast<unsigned long long>(sent),
                                  static_cast<unsigned long long>(sent % 16),
                                  static_cast<unsigned long long>(15 + sent % 10),
                                  static_cast<unsigned long long>(sent % 7));
      // Waits while a full buffer goes out; false once the client is gone.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        break;
    }
    bool whole = false;
    if (sent == *rows)
      whole = co_await out.finish(); // the last chunk: the client knows it has it all
    std::println("report: {} of {} rows{}", sent, *rows, whole ? "" : ", the client left");
    std::fflush(stdout);
  }
};
```

Asked for three rows, a million rows by a client that reads nothing for a second, the
report by a client that leaves after its first piece, and too many rows:

<!-- output: examples/http_report.out -->
```text
GET /report?rows=3
  200 text/csv
  0,sensor-0,15.0
  1,sensor-1,16.1
  2,sensor-2,17.2
  server: report: 3 of 3 rows
GET /report?rows=1000000 (nothing read for a second, then all at once)
  200, 21263890 bytes
  the server's memory at its peak: under 16 MiB: yes
  server: report: 1000000 of 1000000 rows
GET /report?rows=10000000 (the client leaves after its first piece)
  server: report: ... of 10000000 rows, the client left
GET /report?rows=99999999999
  400 ask for /report?rows=N, N up to 10000000
```

No length is set, so the body goes out chunked, and `finish()` writes the last chunk: a
client that gets no last chunk knows the report is cut short. The number of rows is a
stranger's, so it has a limit of its own. A field that you add (`out.add_field`) and
`content_type` are borrowed until the head goes out, a trailer until `finish()` returns:
give them text that outlives the handler, as the literal here.

## Ask another server

The client sends one request at a time on a connection you open, and reads the answer's
body in pieces as the server's did. Here it asks a weather station for its reading and its
log on one connection:

<!-- example: examples/http_fetch.cpp#ask -->
```cpp
// One GET on `client`: prints the status and the body's size, and the body itself when it
// is short. False when the connection cannot carry another request.
vtr::task<bool> get(station_client& client, vtr::alloc::arena& heads, std::string_view path) {
  if (!client.begin("GET", path, "station.local")) { // nothing sent yet; false: no buffer
    std::println("  {}: cannot start the request", path);
    co_return false;
  }
  if (!co_await client.finish()) { // the head goes out: GET has no body
    std::println("  {}: the request did not go out", path);
    co_return false;
  }
  auto head = co_await client.receive(heads);
  if (!head) {
    std::println("  {}: no answer ({})", path, vtr::to_string(head.error()));
    co_return false;
  }
  std::string text;
  std::uint64_t size = 0;
  for (;;) {
    auto piece = co_await client.read(); // borrowed until the next read
    if (!piece) {
      std::println("  {}: {} cut off after {} bytes ({})", path, (*head)->status, size,
                   vtr::to_string(piece.error()));
      co_return false;
    }
    if (piece->empty())
      break;
    size += piece->size();
    if (size <= 64)
      text.append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
  std::println("  {}: {}, {} bytes{}{}", path, (*head)->status, size, size <= 64 ? ": " : "",
               size <= 64 ? std::string_view(text).substr(0, text.find('\n')) : "");
  co_return client.reusable();
}
```

The connection, the client and the memory for the answers' heads come first; the heads
are kept in an arena of yours until you release it:

<!-- example: examples/http_fetch.cpp#client -->
```cpp
http::client_config config;
config.head_timeout = vtr::time::seconds(2); // a station answers at once, or not at all
config.read_timeout = vtr::time::seconds(2);
http::client_stats stats;
station_client client(*stream, executor, buffers, config, stats);
vtr::alloc::page_supply memory; // pages for the response heads
vtr::alloc::arena heads{memory};
if (co_await get(client, heads, "/reading")) {
  heads.release(); // the first head is done with
  co_await get(client, heads, "/log");
}
```

Against a station that answers, a port where nobody listens, one that takes the
connection and says nothing, and one that loses its power in the middle of its log:

<!-- output: examples/http_fetch.out -->
```text
station at port <good>:
  /reading: 200, 23 bytes: 21.4 C, 48 %, 1013 hPa
  /log: 200, 201600 bytes
station at port <nobody>:
  cannot connect (connection refused)
station at port <silent>:
  /reading: no answer (canceled)
  no answer within 2 s
station at port <cut>:
  /reading: 200, 23 bytes: 21.4 C, 48 %, 1013 hPa
  /log: 200 cut off after 100800 bytes (connection reset)
```

The client parses strictly: a server whose answer could be read two ways, or whose chunks
are broken, fails the request. It has no name lookup, TLS, redirects or cookies; the
program connects the stream. After any failure the client is broken: close the stream and
start again on a new one.

## When it goes wrong

The server answers what it can tell from the wire before or without the handler. The
handler sees only that `body.read()` failed, and should stop: the server sends the answer
below, or nothing when the client has gone.

| What the client did | What it gets | Counted in `server_stats` |
|---|---|---|
| sent a head or body too slowly (`head_timeout`, 10 s; `body_timeout`, 30 s) | 408, and the connection closes | `timeouts` |
| sent nothing for `idle_timeout` (30 s) | the connection closes | nothing |
| sent a body over `limits.max_body` | 413 | `bad_requests` |
| sent a head over `limits.max_head` (8192 bytes with its fields) | 431, or 414 for a long target | `bad_requests`, unless the connection's buffer filled first |
| sent broken framing: two lengths, a bad chunk, `Transfer-Encoding` with `Content-Length` | 400 | `bad_requests` |
| came when `connections` were open | 503 with `Retry-After: 1` | `rejected_connections` |
| came when a pool or the memory was empty | 503 | `no_buffer`, `arena_refusals`, `frame_refusals` |
| met a handler that threw | 500 before the head went out; after it, a cut connection | `handler_failures` |

A test of the first program's handler, on simulated time, shows four of them:

<!-- example: examples/http_count_test.cpp#cases -->
```cpp
std::string reply;
co_await talk(b,
              "POST /count HTTP/1.1\r\nHost: x\r\nConnection: close\r\nContent-Length: 20\r\n\r\n"
              "one two\nthree\n four\n",
              3, reply); // three bytes at a time: cut everywhere
show("a text in pieces of 3 bytes", reply);

reply.clear();
const vtr::time::instant asked = b.executor.now();
co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\nhalf", 1000,
              reply);
show("4 of 100 bytes, then nothing", reply);
std::println("  after {} s of virtual time", (b.executor.now() - asked).ns / 1'000'000'000);

reply.clear();
const std::string big(70'000, 'x'); // over the 64 KiB the settings let in
co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 70000\r\n\r\n" + big, 4096,
              reply);
show("a text of 70000 bytes", reply);

reply.clear();
co_await talk(b,
              "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\n"
              "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
              1000, reply); // two lengths: a smuggling attempt
show("a length and chunks at once", reply);
```

<!-- output: examples/http_count_test.out -->
```text
a text in pieces of 3 bytes
  HTTP/1.1 200 OK
  3 lines, 4 words, 20 bytes
4 of 100 bytes, then nothing
  HTTP/1.1 408 Request Timeout
  request body timeout
  after 30 s of virtual time
a text of 70000 bytes
  HTTP/1.1 413 Content Too Large
  content too large
a length and chunks at once
  HTTP/1.1 400 Bad Request
  both transfer-encoding and content-length
requests 2, bad 3, timeouts 1
```

Two things it does not tell you. A client that closes its side in the middle of a body
gets the handler's answer, an empty 200 when the handler stopped at the failed read (the
README's hazards). And the 503 for one connection too many can reach the client as a
reset, when its request had already arrived; `server_config::lingering_rejections` closes
that many gracefully.

The client returns its failures as values of `vtr::errc`:

| `to_string` says | It means |
|---|---|
| `connection refused` | from `connect`: nobody listens there |
| `canceled` | no answer, or no next piece, within `head_timeout` or `read_timeout`; `client_stats::timeouts` counts it |
| `connection reset` | the server closed inside the head, or before the body's end |
| `I/O failure` | an answer that is not HTTP/1.1, or broken framing; `client_stats::bad_responses` |
| `message too long` | a head or chunk line longer than a buffer of the pool, or trailers that do not fit |
| `no buffer space` | the pool had no buffer for the answer |

## Testing your program

The server and the client take any byte stream and any timer, so a test runs them over a
simulated connection whose clock is virtual: 30 seconds of a slow client take none. The
world, the server's settings and a loop that runs it:

<!-- example: examples/http_count_test.cpp#world -->
```cpp
// A simulated network and clock, the server's memory and settings, and the handler.
struct bench {
  vtr::sim::world world;
  vtr::sim::io_backend network{world};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384};
  vtr::paged_buffer_pool<> answers{4096};
  vtr::paged_buffer_pool<> client_buffers{4096};
  vtr::http::server_config config;
  vtr::http::server_stats stats;
  word_counter counter;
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

// Sends `request` to a fresh connection of the server, `piece` bytes at a time, and
// gives what comes back until the server closes or 60 s of virtual time have passed.
vtr::task<void> talk(bench& b, std::string_view request, std::size_t piece, std::string& reply) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(b.network);
  b.executor.spawn(vtr::http::serve_connection(std::move(server), b.executor, b.requests, b.answers,
                                               b.counter, b.config, b.stats, b.stop.token()));
  for (std::size_t at = 0; at < request.size(); at += piece) {
    const std::string_view part = request.substr(at, piece);
    vtr::lease buffer = b.client_buffers.try_acquire();
    std::memcpy(buffer.append(static_cast<std::uint32_t>(part.size())).data(), part.data(),
                part.size());
    (void)co_await vtr::io::write_all(client, std::move(buffer));
  }
  vtr::io::cancel_source give_up;
  const vtr::time::instant end = b.executor.now() + vtr::time::seconds(60);
  vtr::exec::executor::deadline limit(b.executor, give_up, end);
  for (;;) {
    auto got = co_await client.read(b.client_buffers.try_acquire(), give_up.token());
    if (!got.status || *got.status == 0)
      break;
    reply.append(reinterpret_cast<const char*>(got.buffer.bytes().data()), got.buffer.size());
  }
}
```

`vtr::simulation` gives the world and the streams (`vtr/sim/world.hpp`,
`vtr/sim/devices.hpp`); `serve_connection` serves one connection, where `serve` serves a
listener. The same handler, unchanged, is the one the first program serves; cut the
request anywhere (`piece`) and the answer stays the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is strict and well tested: framing against smuggling, every limit and
deadline, pipelining, interop with curl, Python and nginx, and six fuzz targets. What a
program writes around it is setup that the library could do: ten arguments to serve, two
pools, a template for the handler's two unnamed types, an arena for the client's answers,
and no fetch of a URL.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::http::serve(*listener, executor, executor, requests, answers, counter, config,
  stats, connections, stop.token())` breaks 1: ten arguments, the executor twice (as the
  timers and as the spawner), two pools whose buffer sizes the reader must choose. Wanted:
  `http::serve(listener, counter)`, with what it needs from one place and the rest
  defaulted.
- `vtr::uring::legacy::listen(ring, {...})` breaks 2: every server starts with a call
  named "legacy", the socket's form from before failures were thrown, because the server
  takes no other. Wanted: `uring::tcp_listener::listen(ring, at)`.
- `template <class Body, class Out> vtr::task<void> stream(const vtr::http::request_head&
  request, Body& body, Out& out)` breaks 2: the body and the answer are types without a
  name a reader can look up; their members are in `detail/`. Wanted:
  `vtr::task<void> stream(const http::request_head&, http::body_reader&,
  http::response_writer&)`.
- `config.limits.max_body = 1ull << 30;` breaks 3: a handler that reads its body itself,
  so that it need not fit, is still held to the 64 KiB of a buffered one unless the
  program says otherwise. Wanted: a limit that the handler sets for the bodies it reads.
- `vtr::alloc::arena heads{memory};` and `heads.release();` break 1: the client needs an
  arena of the caller's for the answer's head, released by hand between requests. Wanted:
  `auto head = co_await client.receive();`, its head held until the next request.
- `vtr::to_string(head.error())` breaks 2: an answer that does not come in time reads
  `canceled`, as if the program had stopped it. Wanted: `timed_out`.
- `client.begin("GET", path, "station.local")` with the connection made by hand breaks 4:
  "redirects, cookies, ... and connection pooling or name resolution (the composition
  connects the stream)" are not supported. Wanted: `co_await http::fetch(url)` for the
  common case.
- `bool run_until(Done done)`, written in the test, breaks 3: a test of a server writes
  the loop that runs the simulated world and the executor. Wanted: a test bench of the
  library's, `http::testing::bench`, with `talk(request)`.
