// HTTP/1.1 parsing costs: a browser-sized request head through head_parser (with the scans
// the build selected), the scans alone in both versions over a 4 KiB head, and chunked
// decoding.
#include <cstring>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/http/detail/scan.hpp>
#include <vtr/http/parser.hpp>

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

VTR_BENCH_MAIN
