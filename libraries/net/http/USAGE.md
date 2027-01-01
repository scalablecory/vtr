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

A server that counts the lines and words of any text sent to it, on io_uring's sockets:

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
  if (argc > 1) {
    const char* end = argv[1] + std::strlen(argv[1]);
    const auto [last, ec] = std::from_chars(argv[1], end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[1]);
      return 1;
    }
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
  config.limits.max_body = 1ull << 30;           // a text of up to 1 GiB; 64 KiB unless said
  config.body_timeout = vtr::time::seconds(600); // all of it within 10 min; 30 s unless said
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

The handler it serves is a coroutine called once the request's head is in; it reads the
body in pieces and writes the answer:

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
      // io::result<std::span<const std::byte>>: a piece, borrowed until the next read.
      auto piece = co_await body.read();
      // Cut off, too large, too slow or not HTTP: the server answers 400, 413, 408 or 400
      // (or closes when the client is gone), whatever the handler writes after.
      if (!piece)
        co_return;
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

Here it is asked by Python's `http.client`: the poem with a length, the 100 MiB chunked as
it is made:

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
and TCP holds the client back. Two settings bound a body, whether you read it or the
server reads it for you: `limits.max_body` (a `std::uint64_t`, 64 KiB unless set; a longer
body is 413) and `body_timeout`, one deadline for the whole body from the end of its head
(30 s unless set; a slow client and a slow handler both count against it, and the answer
is 408). A 1 GiB text needs both raised, as here.

The handler needs only `<vtr/http/server.hpp>` and `<vtr/coro/task.hpp>`. `Body` and `Out`
are the server's own types, so the handler is a template. `out.write` copies the text into
the response's buffer; `out.content_type` is `text/plain; charset=utf-8` unless set; and a
handler that returns without calling `out.finish()` is finished by the server. An answer
that fits one buffer goes out with a `Content-Length`, a longer one chunked. A request
that the handler refuses without reading its body (the 404 above) is answered once the
body has been read and thrown away, so the next request on the connection can be found.

What it costs: each connection takes one buffer of `requests` for as long as it lives,
each response a buffer of `answers` at a time. Coroutine frames come from the default
pool. With GCC 14 the first streamed request of a connection takes 14 frames (the largest
1104 bytes) and each further one 8 more; with Clang 20 at `-O2` the 14 are elided into
the connection's own frame (the README's "Ownership, cancellation, allocation"). A pool
that is empty is answered at once, 503 or a close (below); nothing waits for a buffer.

Link `vtr::http`, and for the program as it stands `vtr::uring`, `vtr::executor` and
`vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send an answer too large to hold

A report of a million rows is 21263890 bytes. The handler writes it a row at a time; each
`write` that fills a buffer waits until the socket has taken it, up to `write_timeout`
(30 s) for each buffer, and says false once the client has gone, has read nothing for that
long, or no response buffer was free:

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
  static constexpr std::uint64_t most_rows = 10'000'000; // over 200 MB: a stranger chooses

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    // A HEAD gets the head a GET would: the server sends no body for it.
    const bool asking = request.method == "GET" || request.method == "HEAD";
    if (!asking || !rows || *rows > most_rows) {
      out.status = 400;
      (void)co_await out.write("ask for /report?rows=N, N up to 10000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    if (request.method == "HEAD")
      co_return; // the head alone: no rows are made
    std::uint64_t sent = 0;
    for (; sent < *rows; ++sent) {
      char line[64];
      const int n = std::snprintf(line, sizeof line, "%llu,sensor-%llu,%llu.%llu\n",
                                  static_cast<unsigned long long>(sent),
                                  static_cast<unsigned long long>(sent % 16),
                                  static_cast<unsigned long long>(15 + sent % 10),
                                  static_cast<unsigned long long>(sent % 7));
      // Waits while a full buffer goes out, up to `write_timeout` (30 s) for each; false
      // once the client is gone, has read nothing for that long, or no buffer was free.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        break;
    }
    bool whole = false;
    if (sent == *rows)
      whole = co_await out.finish(); // the last chunk, so the client knows it has it all
    std::println("report: {} of {} rows{}", sent, *rows, whole ? "" : ", not delivered");
    std::fflush(stdout);
  }
};
```

Asked for three rows, for the head of a million, a million rows by a client that reads
nothing for a second, the report by a client that leaves after its first piece, and too
many rows:

<!-- output: examples/http_report.out -->
```text
GET /report?rows=3
  200 text/csv, Content-Length: 48
  0,sensor-0,15.0
  1,sensor-1,16.1
  2,sensor-2,17.2
  server: report: 3 of 3 rows
HEAD /report?rows=1000000
  200 text/csv, no body
GET /report?rows=1000000 (nothing read for a second, then all at once)
  200, chunked, 21263890 bytes
  the server's memory at its peak: under 16 MiB: yes
  server: report: 1000000 of 1000000 rows
GET /report?rows=10000000 (the client leaves after its first piece)
  server: report: ... of 10000000 rows, not delivered
GET /report?rows=99999999999
  400 ask for /report?rows=N, N up to 10000000
```

No length is set. Three rows fit one buffer, so they go out with a `Content-Length`; a
million go out chunked, and `finish()` writes the last chunk, so a client that gets none
knows the report is cut short. What a handler writes waits in the response's buffer until
that is full or the handler returns; `flush()` sends it now, for a reader who shall see
the first rows while the handler looks for the next, and so does `out.write(row,
io::flush)` with its row. Once either says true the rows are on their way, and the handler
may compute for long. To an HTTP/1.0 client a long body ends with the connection
instead, and a cut cannot be told from the end. The number of rows is a stranger's, so it
has a limit of its own. A slow reader is bounded only per buffer: one that takes a buffer
just inside each `write_timeout` keeps the handler going for as long as the report lasts.
A field that you add (`out.add_field`) and `content_type` are borrowed until the head goes
out, a trailer until `finish()` returns: give them text that outlives the handler, as the
literal here.

## Write into the response's own buffer

`out.write(text)` copies the text. A handler that makes its bytes itself can ask for the
buffer instead, a room, and fill parts of it, its slices, in any order. They leave in the
order in which they are written. So a bill can begin with its total, which is known last:

<!-- example: examples/http_bill.cpp#bill -->
```cpp
struct item {
  const char* name;
  unsigned cents;
};
constexpr item items[] = {{"coffee", 320}, {"bread", 410}, {"two eggs", 260}};

// "bread                4.10" and a line's end, into `to`; how long it is.
std::size_t put_line(std::span<std::byte> to, const char* name, unsigned cents) {
  const int n = std::snprintf(reinterpret_cast<char*>(to.data()), to.size(), "%-16s%5u.%02u\n",
                              name, cents / 100, cents % 100);
  return static_cast<std::size_t>(n);
}

struct bill {
  vtr::task<void> stream(const vtr::http::request_head&, auto&, vtr::http::room_stream auto& out) {
    auto page = co_await out.send_room(); // a buffer of `answers`, less some 100 bytes
    if (!page)
      co_return; // the client has gone, asked with HEAD, or there is no memory
    constexpr std::size_t line = 32;
    vtr::http::slice total = page.slice(0, line);
    vtr::http::slice rows = page.slice(line, std::size(items) * line);
    std::size_t used = 0;
    unsigned cents = 0;
    for (const item& each : items) {
      used += put_line(rows.bytes().subspan(used), each.name, each.cents);
      cents += each.cents;
    }
    const std::size_t size = put_line(total.bytes(), "To pay", cents);
    // The order of the writes is the order of the page. `first` leaves out what wasn't filled.
    out.write(std::move(total).first(size));
    out.write(std::move(rows).first(used));
  }
};
```

<!-- output: examples/http_bill.out -->
```text
GET /
  200, Content-Length: 100
  To pay              9.90
  coffee              3.20
  bread               4.10
  two eggs            2.60
```

By the type of `out`, `vtr::http::room_stream auto&`, the handler says that it takes
rooms; the same handler serves HTTP/2. This answer is one send with a `Content-Length`,
since the handler doesn't wait behind its first write. What is written when it does wait
goes then, as one chunk. Give the pool of answers two buffers or more for each such
response at once: with one it can be answered 503.

When memory is refused, a handler's own coroutine ends with a 500. When it is the
connection's own, the connection ends and the client gets no answer.

Many lines from one room, and a file of which three parts are read at once, are in
[http2's guide](../http2/USAGE.md#write-into-the-responses-own-buffer).

## Ask another server

The client sends one request at a time on a connection you open, and reads the answer's
body in pieces as the server's did. Here it asks a weather station for its reading and its
log on one connection:

<!-- example: examples/http_fetch.cpp#ask -->
```cpp
// One GET on `client`: prints the status and the body's size, and the body itself when it
// is short. False when the connection cannot carry another request.
vtr::task<bool> get(station_client& client, vtr::alloc::arena& heads, std::string_view path) {
  // Nothing is sent yet. False: a bad method, target or host, or a client not ready for
  // another request.
  if (!client.begin("GET", path, "station.local")) {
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
config.head_timeout = vtr::time::seconds(2);  // a station answers at once, or not at all
config.read_timeout = vtr::time::seconds(2);  // each read
config.body_timeout = vtr::time::seconds(20); // the whole body; unbounded unless set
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
program connects the stream, here with a deadline of 2 s of its own: `connect` without a
cancel token waits out the kernel's retries, about two minutes, against an address that
drops its packets. After a failure of `finish`, `receive` or `read` the client is broken:
close the stream and start again on a new one. A `begin` that returns false has sent
nothing and leaves the client as it was. `read_timeout` bounds each read and
`body_timeout` the whole body; without the second, a server that sends a byte every
second keeps `read` going for ever.

## When it goes wrong

The server answers what it can tell from the wire before or without the handler. A
handler whose `body.read()` fails learns the reason from `piece.error()`, a
`vtr::io::error`: `timed_out` (408), `invalid_argument` (413, 431 or 400),
`no_buffer_space` (503), or `connection_reset` when the client stopped sending (400) or
went. From that failure on the handler's response is given up: what it writes, flushes or
finishes after it is not sent, and the server sends the answer below, as long as no buffer
of the response has gone out; when one has, the connection closes and the client sees the
response cut short, never a whole one. A client that went (a reset) gets nothing.

`canceled` is another matter: the program stops (the token that `serve` was given), and
the rest of the body is not waited for. The handler may still answer: what it writes after
the `canceled`, a status that it sets, or its `finish()` makes the answer stand, and
without any of them the client gets a 503, or sees the response cut when a part has gone.
The stop cuts no answer: what a handler writes when `out.stop()` is requested arrives, and
a send that is under way goes on. So a client that reads nothing holds the program's end
for up to `write_timeout` (30 s), and a second more. To wait less, give `config.cut` the
token of a second `vtr::io::cancel_source` before `serve`, and after the stop let a
`vtr::exec::executor::deadline` request it, five seconds on, say, while `vtr::exec::drain`
waits for the connections: whatever is still being sent ends then.

| What the client did | What it gets | Counted in `server_stats` |
|---|---|---|
| did not send its head within `head_timeout` (ten seconds), counted from its first byte | 408, and the connection closes | `timeouts` |
| did not send its body within `body_timeout` (30 s from the end of the head, however steadily it comes; a slow handler counts too) | 408, and the connection closes | `timeouts` and `bad_requests` |
| sent nothing for `idle_timeout` (30 s) | the connection closes | nothing |
| sent a body over `limits.max_body` | 413; a client still sending may see a reset before it reads it | `bad_requests` |
| sent a head over `limits.max_head` (8192 bytes with its fields) | 431, or 414 for a long target | `bad_requests`, unless the connection's buffer filled first |
| sent broken framing: two different lengths, a bad chunk, `Transfer-Encoding` with `Content-Length` | 400 | `bad_requests` |
| closed its side before the end of its body (a declared length, or the last chunk) | 400, whatever the handler wrote after; after the head went out, a cut connection | `bad_requests` |
| asked for an `Expect` other than `100-continue`, a transfer coding other than chunked, or an HTTP version other than 1.x | 417, 501, 505 | `bad_requests` |
| came when `connections` were open | 503 with `Retry-After: 1`, or a close when no response buffer is free | `rejected_connections` |
| came when a pool or the memory was empty | 503, or a close with no answer when no response buffer is left | `no_buffer`, `arena_refusals`, `frame_refusals` (not every path counts) |
| met a handler that threw | 500 before the head went out; after it, a cut connection | `handler_failures` |

A client that sends its next request before it has the answer to the last one (pipelining)
gets the answers in order. Those that are ready at once share a send; when the next
handler waits for a database, what is ready leaves before it.

A server with tens of thousands of clients, most of them quiet, gives its handler a member
`vtr::time::duration quiet_after() const noexcept { return vtr::http::default_quiet; }`.
A connection that nobody asks anything for that time (a second) then gives its 16 KiB
buffer back and waits with 256 bytes. It takes a buffer for the next request. The
program panics when there is none: let that pool grow, or give it a buffer for each
connection that `max_connections` lets in.

A test of the first program's handler, on simulated time, shows four of the rows and a
success:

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
co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\nhalf", 1000,
              reply, true);
show("4 of 100 bytes, then the client stops sending", reply);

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
4 of 100 bytes, then the client stops sending
  HTTP/1.1 400 Bad Request
  request body incomplete
a text of 70000 bytes
  HTTP/1.1 413 Content Too Large
  content too large
a length and chunks at once
  HTTP/1.1 400 Bad Request
  both transfer-encoding and content-length
requests 3, bad 4, timeouts 1
```

The cut-off body's 400 is the server's, counted in `bad_requests` with the 408, the 413
and the smuggling attempt's 400; `requests` counts the requests a handler was called
for. The 503 for one
connection too many can reach the client as a reset when its request had already arrived;
`server_config::lingering_rejections` (an `unsigned`, 0 unless set) is how many such
connections at once are closed gracefully instead.

The client returns its failures as values of `vtr::errc`:

| `to_string` says | It means |
|---|---|
| `connection refused` | from `connect`: nobody listens there |
| `canceled` | no answer within `head_timeout`, no next piece within `read_timeout`, or not the whole body within `body_timeout`; `client_stats::timeouts` counts it |
| `connection reset` | the server closed inside the head, or before the body's end; `bad_responses` |
| `I/O failure` | an answer that is not HTTP/1.1, broken framing, a head over `limits.max_head` or trailers over `max_trailer`, or a head the arena refused; `bad_responses` |
| `message too long` | a head or a chunk's trailers that fill a buffer of the pool; `bad_responses` |
| `no buffer space` | from `receive`: the pool had no buffer for the answer |
| anything else (`broken pipe`, ...) | the stream's own failure, passed on |

`finish` says false with no code: the request did not go out, for want of a buffer or
because the stream failed.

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
      if (vtr::exec::turn(executor, world) || done())
        continue;
      const vtr::time::instant next = std::min(executor.next_timer(), world.next_event());
      if (next == vtr::time::instant::max())
        return false;
      world.wait(next);
    }
    return true;
  }
};

// Sends `request` to a fresh connection of the server, `piece` bytes at a time (at most a
// client buffer's 4096), then stops sending if `hang_up`, and gives what comes back until
// the server closes or 60 s of virtual time have passed.
vtr::task<void> talk(bench& b, std::string_view request, std::size_t piece, std::string& reply,
                     bool hang_up = false) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(b.network);
  b.executor.spawn(vtr::http::serve_connection(std::move(server), b.executor, b.requests, b.answers,
                                               b.counter, b.config, b.stats, b.stop.token()));
  for (std::size_t at = 0; at < request.size(); at += piece) {
    const std::string_view part = request.substr(at, piece);
    vtr::lease buffer = b.client_buffers.try_acquire();
    if (!buffer || part.size() > buffer.capacity()) {
      reply = "the test's client has no buffer for it";
      co_return;
    }
    std::memcpy(buffer.append(static_cast<std::uint32_t>(part.size())).data(), part.data(),
                part.size());
    const auto sent = co_await vtr::io::write_all(client, std::move(buffer));
    if (!sent.status) {
      reply = "the server stopped reading";
      co_return;
    }
  }
  if (hang_up)
    client.shutdown_write();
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
`vtr/sim/devices.hpp`), and the test links `vtr::simulation` beside `vtr::http`,
`vtr::executor` and `vtr::pools`. `serve_connection` serves one connection, where `serve`
serves a listener; unlike `serve`, it lets the `vtr::out_of_space` of a refused frame
escape, so a program that spawns it under memory pressure catches it there. The same
handler, unchanged, is the one the first program serves; cut the request anywhere up to
a client buffer's 4096 bytes (`piece`) and the answer stays the same.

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

- `vtr::http::serve(*listener, executor, executor, requests, answers, counter, config, stats, connections, stop.token())`
  breaks 1: ten arguments, the executor twice (as the timers and as the spawner), two
  pools whose buffer sizes the reader must choose. Wanted:
  `http::serve(listener, counter)`, with what it needs from one place and the rest
  defaulted.
- `vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});`
  breaks 2: every server starts with a call named "legacy", the socket's form from before
  failures were thrown, because the server takes no other. Wanted:
  `uring::tcp_listener::listen(ring, at)`.
- `template <class Body, class Out> vtr::task<void> stream(const vtr::http::request_head&
  request, Body& body, Out& out)` breaks 2: the body and the answer are types without a
  name a reader can look up; their members are in `detail/`. Wanted:
  `vtr::task<void> stream(const http::request_head&, http::body_reader&,
  http::response_writer&)`.
- `config.limits.max_body = 1ull << 30;` breaks 3: a handler that reads its body itself,
  so that it need not fit, is still held to the 64 KiB of a buffered one unless the
  program says otherwise. Wanted: a limit that the handler sets for the bodies it reads.
- `config.body_timeout = vtr::time::seconds(600);` breaks 3: the body's deadline is one
  for the whole body, so a large upload needs it raised by a guess at the link's speed,
  and a slow handler spends the client's time. Wanted: a deadline on progress (so many
  bytes in each window) beside the total.
- `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))` breaks
  3: in a loop of up to 10 million rows, a reader that takes a buffer just inside each
  `write_timeout` holds the handler for as long as the report lasts. Wanted: a total or a
  progress bound on a response, as for a body.
- `vtr::alloc::arena heads{memory};` breaks 1: the client needs an arena of the caller's
  for the answer's head, released by hand between requests (`heads.release()`). Wanted:
  `auto head = co_await client.receive();`, its head held until the next request.
- `vtr::to_string(head.error())` breaks 2: an answer that does not come in time reads
  `canceled`, as if the program had stopped it. Wanted: `timed_out`.
- "connection pooling or name resolution (the composition connects the stream)" breaks 4:
  these, redirects and cookies are not supported, so a program connects by hand and calls
  `client.begin("GET", path, "station.local")`. Wanted: `co_await http::fetch(url)` for
  the common case.
- `bool run_until(Done done)` breaks 3: a test of a server writes the loop that runs the
  simulated world and the executor. Wanted: a test bench of the library's,
  `http::testing::bench`, with `talk(request)`.
