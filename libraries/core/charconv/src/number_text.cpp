// `parse`: a number's text as an integer and an exponent (detail/number_text.hpp).
#include <vtr/charconv/detail/number_text.hpp>

namespace vtr::charconv::detail {
namespace {

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// The counts of digits saturate here, and the exponent stops growing once it reaches it
// (ending under ten times it), so no int overflows ("1e99999999999"). Below it every count
// is exact: a text whose counts reach it is over 100 MB, and the README states the limit.
constexpr int exponent_clamp = 100'000'000;

} // namespace

bool parse(std::string_view text, parsed& out) noexcept {
  const std::size_t size = text.size();
  std::size_t at = 0;
  int kept = 0;                            // significant digits in the significand
  int point = 0;                           // the exponent that the point's place gives
  const auto digits = [&](bool fraction) { // whether there is one at least
    const std::size_t start = at;
    for (; at < size && is_digit(text[at]); ++at) {
      const int digit = text[at] - '0';
      if (kept < kept_digits) {
        out.significand = out.significand * 10 + static_cast<unsigned>(digit);
        kept += out.significand != 0 ? 1 : 0; // a leading zero is not significant
        point -= fraction && point > -exponent_clamp ? 1 : 0;
      } else {
        out.more_digits |= digit != 0;
        point += !fraction && point < exponent_clamp ? 1 : 0;
      }
    }
    return at != start;
  };
  if (at < size && text[at] == '-') {
    out.negative = true;
    ++at;
  }
  bool any = digits(false);
  if (at < size && text[at] == '.') {
    ++at;
    any |= digits(true);
  }
  if (!any)
    return false;
  int exponent = 0;
  if (at < size && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    const bool down = at < size && text[at] == '-';
    if (at < size && (text[at] == '+' || text[at] == '-'))
      ++at;
    const std::size_t start = at;
    for (; at < size && is_digit(text[at]); ++at)
      if (exponent < exponent_clamp)
        exponent = exponent * 10 + (text[at] - '0');
    if (at == start)
      return false;
    if (down)
      exponent = -exponent;
  }
  out.exponent = point + exponent;
  return at == size;
}

} // namespace vtr::charconv::detail
