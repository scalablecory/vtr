// HTTP/1.1 parsing costs: a browser-sized request head through head_parser (with the scans the
// build selected) and through request_parser, whole and split at each offset, the scans alone in
// both versions over a 4 KiB head, and chunked decoding; and a whole request through the server
// (parse, handler, response head and body, write) on an in-memory stream whose operations complete
// at once.
#include <cstring>
#include <string>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/room.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/http/detail/scan.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/request_parser.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

namespace {
// About 480 bytes, the shape of a browser GET.
const std::string browser_get =
    "GET /static/app/main.css?v=20261207 HTTP/1.1\r\n"
    "Host: vtr.local\r\n"
    "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0\r\n"
    "Accept: text/css,*/*;q=0.1\r\n"
    "Accept-Language: en-US,en;q=0.5\r\n"
    "Accept-Encoding: gzip, deflate, br, zstd\r\n"
    "Referer: http://vtr.local/\r\n"
    "Connection: keep-alive\r\n"
    "Cookie: session=0123456789abcdef0123456789abcdef; theme=dark\r\n"
    "Sec-Fetch-Dest: style\r\n"
    "Sec-Fetch-Mode: no-cors\r\n"
    "Sec-Fetch-Site: same-origin\r\n"
    "Priority: u=2\r\n"
    "\r\n";

std::string big_head() {
  std::string s = "GET / HTTP/1.1\r\nHost: a\r\n";
  while (s.size() < 4000)
    s += "X-Filler: " + std::string(60, 'v') + "\r\n";
  return s + "\r\n";
}
const std::string four_k = big_head();
const std::string long_value(4096, 'v'); // one field value: the scan runs to the end
} // namespace

// The field entries go into one arena over a room, rewound to its start after each parse,
// as a connection's arena is released after each request: the parse alone is measured.
BENCHMARK("http: parse a 480-byte browser request head", n) {
  http::limits lim;
  static alloc::testing::room_for<8192> room;
  alloc::arena entries(room.bytes);
  const alloc::arena::position start = entries.mark();
  for (std::uint64_t i = 0; i < n; ++i) {
    http::head_parser p;
    http::request_head h;
    bench::do_not_optimize(p.feed({browser_get.data(), browser_get.size()}, lim, h, entries));
    bench::do_not_optimize(h.field_count);
    entries.rewind(start);
  }
}

// The browser head through head_parser split in two at every offset in turn (offset i mod
// the head's size plus one): the first part fed, then the whole, as a connection buffer
// grows. A run of a multiple of (size + 1) iterations is the mean over the offsets.
BENCHMARK("http: browser head, head_parser, split at each offset", n) {
  http::limits lim;
  static alloc::testing::room_for<8192> room;
  alloc::arena entries(room.bytes);
  const alloc::arena::position start = entries.mark();
  const std::size_t size = browser_get.size();
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t cut = static_cast<std::size_t>(i % (size + 1));
    http::head_parser p;
    http::request_head h;
    bench::do_not_optimize(p.feed({browser_get.data(), cut}, lim, h, entries));
    bench::do_not_optimize(p.feed({browser_get.data(), size}, lim, h, entries));
    bench::do_not_optimize(h.field_count);
    entries.rewind(start);
  }
}

// The same head through request_parser (vtr/http/request_parser.hpp), the parse kernel:
// whole, then cut at each offset in turn into two buffers that are not adjacent in memory
// (two copies of the head), so a token the cut splits is copied into the arena as a seam
// in a stream's buffers makes it.
BENCHMARK("http: browser head, request_parser, whole", n) {
  http::limits lim;
  static alloc::testing::room_for<8192> room;
  alloc::arena arena(room.bytes);
  const alloc::arena::position start = arena.mark();
  for (std::uint64_t i = 0; i < n; ++i) {
    http::request_head h;
    http::request_parser p(h, lim, arena);
    std::size_t consumed = 0;
    bench::do_not_optimize(p.feed({browser_get.data(), browser_get.size()}, consumed));
    bench::do_not_optimize(h.field_count);
    arena.rewind(start);
  }
}

BENCHMARK("http: browser head, request_parser, split at each offset", n) {
  http::limits lim;
  static alloc::testing::room_for<8192> room;
  alloc::arena arena(room.bytes);
  const alloc::arena::position start = arena.mark();
  const std::string other = browser_get; // the second buffer: another allocation
  const std::size_t size = browser_get.size();
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t cut = static_cast<std::size_t>(i % (size + 1));
    const std::span<const char> buffers[] = {{browser_get.data(), cut},
                                             {other.data() + cut, size - cut}};
    http::request_head h;
    http::request_parser p(h, lim, arena);
    parse::position at;
    bench::do_not_optimize(p.feed(buffers, at));
    bench::do_not_optimize(h.field_count);
    arena.rewind(start);
  }
}

BENCHMARK("http: parse a 4 KiB request head", n) {
  http::limits lim;
  static alloc::testing::room_for<8192> room;
  alloc::arena entries(room.bytes);
  const alloc::arena::position start = entries.mark();
  for (std::uint64_t i = 0; i < n; ++i) {
    http::head_parser p;
    http::request_head h;
    bench::do_not_optimize(p.feed({four_k.data(), four_k.size()}, lim, h, entries));
    entries.rewind(start);
  }
}

BENCHMARK("http: find head end, portable, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::find_head_end_portable(four_k, 0));
}
BENCHMARK("http: validate field values, portable, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::invalid_value_char_portable(long_value));
}
#if VTR_HTTP_HAVE_SSE2
BENCHMARK("http: find head end, SSE2, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::find_head_end_sse2(four_k, 0));
}
BENCHMARK("http: validate field values, SSE2, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::invalid_value_char_sse2(long_value));
}
#endif
#if VTR_HTTP_HAVE_NEON
BENCHMARK("http: find head end, NEON, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::find_head_end_neon(four_k, 0));
}
BENCHMARK("http: validate field values, NEON, 4 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(http::detail::invalid_value_char_neon(long_value));
}
#endif

BENCHMARK("http: chunked decode, 64 KiB in 4 KiB chunks", n) {
  std::string body;
  for (int c = 0; c < 16; ++c)
    body += "1000\r\n" + std::string(4096, 'd') + "\r\n";
  body += "0\r\n\r\n";
  std::string work;
  http::limits lim;
  lim.max_body = 1 << 20;
  for (std::uint64_t i = 0; i < n; ++i) {
    work = body;
    http::chunked_decoder d;
    bench::do_not_optimize(d.feed({work.data(), work.size()}, lim).produced);
  }
}

namespace {
// A byte stream that hands the server `requests` copies of `request`, one per read, and
// swallows writes; every operation is complete when issued.
template <class T>
struct ready {
  T value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  T await_resume() noexcept { return std::move(value); }
};
struct mem_stream {
  std::string_view request;
  std::uint64_t* requests;
  std::uint64_t* written;
  ready<io::completion<std::size_t>> read(lease l, io::cancel_token = {}) noexcept {
    if (*requests == 0)
      return {{0, std::move(l)}};
    --*requests;
    auto sp = l.spare();
    const std::size_t n = std::min(sp.size(), request.size());
    std::memcpy(sp.data(), request.data(), n);
    l.commit(static_cast<std::uint32_t>(n));
    return {{n, std::move(l)}};
  }
  // Writes made, when counted, but for the empty one that ends the connection.
  std::uint64_t* sends = nullptr;
  ready<io::completion<std::size_t>> write(lease l, io::cancel_token = {},
                                           io::write_mode mode = io::write) noexcept {
    const std::size_t n = l.size();
    *written += n;
    if (sends && (n != 0 || !mode.ends()))
      ++*sends;
    return {{n, std::move(l)}};
  }
  io::result<void> shutdown_write() noexcept { return {}; }
  void close() noexcept {}
};
// Time stands still and deadlines never fire.
struct still_timers {
  time::instant now() const noexcept { return time::instant{1'000'000'000}; }
  ready<io::result<void>> sleep_until(time::instant, io::cancel_token = {}) noexcept { return {}; }
  struct deadline {
    deadline(still_timers&, io::cancel_source&, time::instant) noexcept {}
  };
};
struct hello {
  void operator()(const http::request&, http::response& rs) { rs.write("Hello from vtr!\n"); }
};
// The same response from a head prepared at compile time (prepared_head): the status line
// and Content-Type copied, the rest written per response. The bytes are hello's.
struct text_ok {
  static constexpr std::uint16_t status = 200;
  static constexpr auto fields() noexcept {
    return std::array{http::field{"Content-Type", http::default_content_type()}};
  }
};
struct hello_prepared {
  void operator()(const http::request&, http::response& rs) {
    (void)rs.use(http::prepared_head<text_ok>);
    rs.write("Hello from vtr!\n");
  }
};

// Four extra fields per response, added per message or prepared once (decision 0028).
struct dynamic_fields {
  void operator()(const http::request&, http::response& rs) {
    rs.add_field("Cache-Control", "no-store");
    rs.add_field("X-Content-Type-Options", "nosniff");
    rs.add_field("X-Frame-Options", "DENY");
    rs.add_field("Referrer-Policy", "no-referrer");
    rs.write("Hello from vtr!\n");
  }
};
constexpr auto prepared_ok = http::prepare_response<200>([] {
  return std::array{
      http::field{"Cache-Control", "no-store"}, http::field{"X-Content-Type-Options", "nosniff"},
      http::field{"X-Frame-Options", "DENY"}, http::field{"Referrer-Policy", "no-referrer"}};
});
struct prepared_fields_handler {
  void operator()(const http::request&, http::response& rs) {
    (void)rs.use(prepared_ok);
    rs.write("Hello from vtr!\n");
  }
};
// Streams one owned 1000-byte buffer, with room for the head in front of it or without.
struct owned_body {
  buffer_pool* resp;
  std::uint32_t headroom;
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    lease l = resp->try_acquire(headroom);
    std::memset(l.append(1000).data(), 'b', 1000);
    out.content_length = 1000;
    (void)co_await out.write(std::move(l));
  }
};

// A small answer of a streaming handler, as text and in a room (decision 0294).
struct small_text {
  task<void> stream(const http::request_head&, auto&, auto& out) {
    (void)co_await out.write(std::string_view("Hello from vtr!\n"));
  }
};
struct small_room {
  task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
    static constexpr std::string_view text = "Hello from vtr!\n";
    auto room = co_await out.send_room();
    http::slice piece = room.slice(0, text.size());
    std::memcpy(piece.bytes().data(), text.data(), text.size());
    out.write(std::move(piece));
  }
};

// `n` reads of `request`, which holds `per_read` requests.
template <class Handler>
std::uint64_t round_trips(std::uint64_t n, std::string_view request, Handler h = {},
                          fixed_buffer_pool<4096, 2>* resp = nullptr, std::uint64_t per_read = 1) {
  fixed_buffer_pool<16384, 2> conn_pool;
  fixed_buffer_pool<4096, 2> own_resp;
  fixed_buffer_pool<4096, 2>& resp_pool = resp ? *resp : own_resp;
  still_timers t;
  http::server_config cfg;
  http::server_stats stats;
  std::uint64_t left = n, written = 0, sends = 0;
  mem_stream s{request, &left, &written};
  s.sends = &sends;
  start_detached(
      http::serve_connection(s, t, conn_pool, resp_pool, h, cfg, stats, io::cancel_token{}));
  bench::do_not_optimize(written);
  if (stats.requests != n * per_read)
    __builtin_trap();
  return sends;
}
void round_trips(std::uint64_t n, std::string_view request) { round_trips<hello>(n, request); }

// Sends per response, which the benchmarks check (they are not timings).
void expect_sends(std::uint64_t sends, std::uint64_t n, std::uint64_t per) {
  if (sends != n * per)
    __builtin_trap();
}

// The decision 0028 alternative: a static head image sent as its own borrowed segment, then
// the rest, against copying it into the response buffer with the body (one send).
constexpr std::string_view static_head =
    "HTTP/1.1 200 OK\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
    "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nServer: vtr\r\n";
void head_sends(std::uint64_t n, bool borrowed) {
  fixed_buffer_pool<4096, 2> pool;
  std::uint64_t none = 0, written = 0, sends = 0;
  mem_stream s{{}, &none, &written};
  s.sends = &sends;
  const char body[] = "Content-Length: 16\r\n\r\nHello from vtr!\n";
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = pool.try_acquire();
    if (borrowed) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read from
      lease img =
          lease::borrow({reinterpret_cast<std::byte*>(const_cast<char*>(static_head.data())),
                         static_head.size()});
      img.commit(static_cast<std::uint32_t>(static_head.size()));
      (void)s.write(std::move(img)).await_resume();
    } else {
      std::memcpy(l.append(static_cast<std::uint32_t>(static_head.size())).data(),
                  static_head.data(), static_head.size());
    }
    std::memcpy(l.append(sizeof body - 1).data(), body, sizeof body - 1);
    (void)s.write(std::move(l)).await_resume();
  }
  bench::do_not_optimize(written);
  expect_sends(sends, n, borrowed ? 2 : 1);
}
} // namespace

// Prepared against dynamic fields: the same four fields per response.
BENCHMARK("http: round trip, four fields added per response", n) {
  expect_sends(round_trips<dynamic_fields>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n"), n, 1);
}
BENCHMARK("http: round trip, four fields from a prepared response", n) {
  expect_sends(round_trips<prepared_fields_handler>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n"),
               n, 1);
}
// Buffered head plus body against separate sends: a streamed owned body with room for the
// head goes in one send; without room, the head goes alone first.
BENCHMARK("http: round trip, owned body with the head in its headroom (1 send)", n) {
  fixed_buffer_pool<4096, 2> resp;
  expect_sends(round_trips<owned_body>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n",
                                       owned_body{&resp, 512}, &resp),
               n, 1);
}
// (32 bytes: room for chunk framing, not for the head; with none it would be copied.)
BENCHMARK("http: round trip, owned body without room for the head (2 sends)", n) {
  fixed_buffer_pool<4096, 2> resp;
  expect_sends(round_trips<owned_body>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n",
                                       owned_body{&resp, 32}, &resp),
               n, 2);
}
BENCHMARK("http: round trip, a streamed answer of 16 bytes, as text (1 send)", n) {
  expect_sends(round_trips<small_text>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n"), n, 1);
}
BENCHMARK("http: round trip, a streamed answer of 16 bytes, in a room (1 send)", n) {
  expect_sends(round_trips<small_room>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n"), n, 1);
}
// Pipelined requests (decision 0052): a response whose next request is already in the
// buffer is held and leaves with the next one's, so eight GETs in one read get one send
// (it was eight, one per response).
BENCHMARK("http: round trip, eight pipelined GETs per read (1 send per 8 responses)", n) {
  static const std::string eight = [] {
    std::string s;
    for (int i = 0; i < 8; ++i)
      s += "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n";
    return s;
  }();
  const std::uint64_t reads = n / 8 ? n / 8 : 1; // n requests, about
  expect_sends(round_trips<hello>(reads, eight, {}, nullptr, 8), reads, 1);
}
BENCHMARK("http: static head image copied with the body (1 send)", n) { head_sends(n, false); }
BENCHMARK("http: static head image borrowed as its own segment (2 sends)", n) {
  head_sends(n, true);
}

BENCHMARK("http: request round trip in memory, minimal GET, keep-alive", n) {
  round_trips(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n");
}
// The same exchange with the head prepared at compile time (decisions 0028 and 0048).
BENCHMARK("http: request round trip in memory, minimal GET, keep-alive, prepared head", n) {
  round_trips<hello_prepared>(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n");
}
BENCHMARK("http: request round trip in memory, 480-byte browser GET, keep-alive", n) {
  round_trips(n, browser_get);
}

// The request arenas' pages from the heap with one spare kept (arena_memory's default, as
// web_host::arena_pages has it) or from a paged_buffer_pool of 4 KiB buffers (decision
// 0113): the two page sources a host can give its arenas.
void arena_round_trips(std::uint64_t n, bool from_pool) {
  fixed_buffer_pool<16384, 2> conn_pool;
  fixed_buffer_pool<4096, 2> resp_pool;
  paged_buffer_pool<> pages(4096);
  alloc::arena_memory memory{};
  if (from_pool)
    memory.pages = &pages;
  still_timers t;
  http::server_config cfg;
  http::server_stats stats;
  std::uint64_t left = n, written = 0;
  mem_stream s{"GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n", &left, &written};
  hello h;
  start_detached(http::serve_connection(s, t, conn_pool, resp_pool, h, cfg, stats,
                                        io::cancel_token{}, vtr::default_frames, memory));
  bench::do_not_optimize(written);
  if (stats.requests != n || memory.stats.pages_taken < (n ? 1u : 0u))
    __builtin_trap();
}
BENCHMARK("http: request round trip, arena pages from the heap with a spare", n) {
  arena_round_trips(n, false);
}
BENCHMARK("http: request round trip, arena pages from a paged_buffer_pool", n) {
  arena_round_trips(n, true);
}

VTR_BENCH_MAIN
