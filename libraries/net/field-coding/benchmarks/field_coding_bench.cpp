// What a field-section decoder pays for its primitives: Huffman decoding a browser's
// user agent and a cookie, Huffman encoding the same, and prefix integers at both widths.
#include <cstdint>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

using namespace vtr;

namespace {
constexpr std::string_view user_agent =
    "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0";
constexpr std::string_view cookie = "session=0123456789abcdef0123456789abcdef; theme=dark";
} // namespace

BENCHMARK("field-coding: Huffman decode a 72-octet user agent", n) {
  std::byte enc[128];
  const std::size_t m = field_coding::huffman_encode(user_agent, enc);
  char dec[128];
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(enc[0]);
    bench::do_not_optimize(field_coding::huffman_decode({enc, m}, dec));
  }
}

BENCHMARK("field-coding: Huffman encode a 52-octet cookie", n) {
  std::byte enc[128];
  for (std::uint64_t i = 0; i < n; ++i) {
    std::string_view s = cookie;
    bench::do_not_optimize(s);
    bench::do_not_optimize(field_coding::huffman_encode(s, enc));
    bench::do_not_optimize(enc[0]);
  }
}

BENCHMARK("field-coding: decode a 3-octet and a 9-octet integer", n) {
  std::byte a[16], b[16];
  const std::size_t na = field_coding::encode_integer(a, 1337u, 5, 0);
  const std::size_t nb = field_coding::encode_integer(b, std::uint64_t{1} << 50, 3, 0);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(a[0]);
    bench::do_not_optimize(field_coding::decode_integer({a, na}, 5));
    bench::do_not_optimize(field_coding::decode_integer<std::uint64_t>({b, nb}, 3));
  }
}

VTR_BENCH_MAIN
