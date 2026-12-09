// HTTP/1.1 parsing costs: a browser-sized request head through head_parser (with the scans
// the build selected), the scans alone in both versions over a 4 KiB head, and chunked
// decoding; and a whole request through the server (parse, handler, response head and
// body, write) on an in-memory stream whose operations complete at once.
#include <cstring>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/http/detail/scan.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/server.hpp>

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

BENCHMARK("http: parse a 480-byte browser request head", n) {
  http::limits lim;
  for (std::uint64_t i = 0; i < n; ++i) {
    http::head_parser p;
    http::request_head h;
    bench::do_not_optimize(p.feed({browser_get.data(), browser_get.size()}, lim, h));
    bench::do_not_optimize(h.field_count);
  }
}

BENCHMARK("http: parse a 4 KiB request head", n) {
  http::limits lim;
  for (std::uint64_t i = 0; i < n; ++i) {
    http::head_parser p;
    http::request_head h;
    bench::do_not_optimize(p.feed({four_k.data(), four_k.size()}, lim, h));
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
  ready<io::completion<std::size_t>> write(lease l, io::cancel_token = {},
                                           io::write_option = io::write_option::none) noexcept {
    const std::size_t n = l.size();
    *written += n;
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
    [[nodiscard]] bool active() const noexcept { return true; } // time never passes here
  };
};
struct hello {
  void operator()(const http::request&, http::response& rs) { rs.write("Hello from vtr!\n"); }
};

void round_trips(std::uint64_t n, std::string_view request) {
  fixed_buffer_pool<16384, 2> conn_pool;
  fixed_buffer_pool<4096, 2> resp_pool;
  still_timers t;
  hello h;
  http::server_config cfg;
  cfg.max_requests_per_connection = ~std::uint32_t{0};
  http::server_stats stats;
  std::uint64_t left = n, written = 0;
  start_detached(http::serve_connection(mem_stream{request, &left, &written}, t, conn_pool,
                                        resp_pool, h, cfg, stats, io::cancel_token{}));
  bench::do_not_optimize(written);
  if (stats.requests != n)
    __builtin_trap();
}
} // namespace

BENCHMARK("http: request round trip in memory, minimal GET, keep-alive", n) {
  round_trips(n, "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n");
}
BENCHMARK("http: request round trip in memory, 480-byte browser GET, keep-alive", n) {
  round_trips(n, browser_get);
}

VTR_BENCH_MAIN
