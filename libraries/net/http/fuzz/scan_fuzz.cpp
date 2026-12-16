// Differential fuzzing of the head parser's byte scans: the SIMD and portable versions
// must agree on every input and every starting offset, and the parser built on them must
// agree with a parser fed one byte at a time (which exercises the resume logic).
#include <cstdint>
#include <cstring>
#include <vtr/http/detail/scan.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/testing/entries.hpp>

using namespace vtr::http;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 1 << 14)
    return 0;
  const std::string_view s(reinterpret_cast<const char*>(data), size);
  // The SIMD scans the parser selects (SSE2 on x86-64, NEON on AArch64) against the
  // portable ones.
  if constexpr (detail::simd) {
    for (std::size_t from = 0; from <= size && from < 48; ++from)
      if (detail::find_head_end(s, from) != detail::find_head_end_portable(s, from) ||
          detail::find_crlf(s, from) != detail::find_crlf_portable(s, from))
        __builtin_trap();
    for (std::size_t off = 0; off < 16 && off <= size; ++off) {
      const auto t = s.substr(off);
      if (detail::invalid_value_char(t) != detail::invalid_value_char_portable(t))
        __builtin_trap();
      if (detail::invalid_target_char(t) != detail::invalid_target_char_portable(t))
        __builtin_trap();
      if (detail::count_lf(t) != detail::count_lf_portable(t))
        __builtin_trap();
      // A value followed by readable bytes, which must not count.
      for (std::size_t len = 0; len <= t.size() && len < 40; ++len)
        if (detail::invalid_value_char(t.substr(0, len), s.data() + s.size()) !=
            detail::invalid_value_char_portable(t.substr(0, len)))
          __builtin_trap();
    }
  }
  // Whole input at once against byte at a time.
  limits lim;
  head_parser a, b;
  request_head ha, hb;
  vtr::http::testing::entries<> ea, eb;
  const head_state sa = a.feed({s.data(), s.size()}, lim, ha, ea);
  head_state sb = head_state::incomplete;
  for (std::size_t n = 1; n <= size && sb == head_state::incomplete; ++n)
    sb = b.feed({s.data(), n}, lim, hb, eb);
  if (sa != sb)
    __builtin_trap();
  if (sa == head_state::complete &&
      (a.head_size() != b.head_size() || ha.field_count != hb.field_count ||
       ha.target != hb.target || ha.content_length != hb.content_length || ha.body != hb.body))
    __builtin_trap();
  if (sa == head_state::failed && a.error().status != b.error().status)
    __builtin_trap();
  return 0;
}
