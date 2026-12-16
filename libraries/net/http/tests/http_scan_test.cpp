// The head parser's byte scans (detail/scan.hpp): the SIMD version the build selects
// against the portable one, at every alignment and block boundary, and the line count
// past the point where its per-byte counters must be summed.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/http/detail/scan.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

TEST_CASE("http: SIMD and portable scans agree, at every alignment and boundary") {
  // A deterministic generator over an alphabet rich in the bytes the scans care about.
  std::uint64_t x = 0x9e3779b97f4a7c15;
  auto next = [&] {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
  };
  const char alphabet[] = {'\r',   '\n',   'a',    ' ',    '\t',   '\x7f', '\x00', '\x1f',
                           '\x20', '\x21', '\x7e', '\x80', '\xff', ':',    '/'};
  std::uint64_t compared = 0;
  for (int round = 0; round < 3000; ++round) {
    std::string s(next() % 80, 'x');
    for (char& c : s)
      if (next() % 4 == 0)
        c = alphabet[next() % sizeof alphabet];
    for (std::size_t from = 0; from <= s.size(); ++from) {
      CHECK_EQ(http::detail::find_head_end(s, from), http::detail::find_head_end_portable(s, from));
      CHECK_EQ(http::detail::find_crlf(s, from), http::detail::find_crlf_portable(s, from));
      const std::string_view t = std::string_view(s).substr(from);
      CHECK_EQ(http::detail::invalid_value_char(t), http::detail::invalid_value_char_portable(t));
      CHECK_EQ(http::detail::invalid_target_char(t), http::detail::invalid_target_char_portable(t));
      CHECK_EQ(http::detail::count_lf(t), http::detail::count_lf_portable(t));
      // A value followed by readable bytes (bad ones too, which must not count).
      const std::string_view v = t.substr(0, next() % (t.size() + 1));
      CHECK_EQ(http::detail::invalid_value_char(v, s.data() + s.size()),
               http::detail::invalid_value_char_portable(v));
      ++compared;
    }
  }
  CHECK(compared > 100000u);
  // The terminator straddling a 16-byte block, and at the very end.
  for (std::size_t at = 0; at < 40; ++at) {
    std::string s(at, 'a');
    s += "\r\n\r\n";
    CHECK_EQ(http::detail::find_head_end(s, 0), at);
    s.pop_back();
    CHECK_EQ(http::detail::find_head_end(s, 0), http::detail::not_found);
  }
}

TEST_CASE("http: the line count is exact past 255 blocks of line feeds") {
  // Every byte a LF, so each per-byte counter of the SIMD count would pass 255 (and wrap)
  // if it were not summed first; and lengths around one sum's 255 blocks and a tail.
  for (const std::size_t n :
       {std::size_t{0}, std::size_t{15}, std::size_t{16}, std::size_t{4079}, std::size_t{4080},
        std::size_t{4081}, std::size_t{4096}, std::size_t{8160}, std::size_t{10007}}) {
    const std::string s(n, '\n');
    CHECK_EQ(http::detail::count_lf(s), n);
    CHECK_EQ(http::detail::count_lf_portable(s), n);
  }
  std::string mixed;
  for (int i = 0; i < 1000; ++i)
    mixed += "X-Filler: v\r\n";
  CHECK_EQ(http::detail::count_lf(mixed), 1000u);
}
