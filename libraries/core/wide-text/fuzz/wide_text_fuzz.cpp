// The input as the text of a number: `from_text` gives what the grammar and a count of
// digits say, and for a number that fits, `text` writes the same digits back without the
// zeros in front. Checked at 128 and 192 bits, unsigned and signed.
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/wide/text.hpp>

namespace wide = vtr::wide;
using vtr::charconv::error;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

// `limit` is the largest magnitude that fits, in decimal.
template <class Number>
void check_text(std::string_view text, bool takes_sign, std::string_view limit,
                std::string_view negative_limit) {
  const auto number = wide::from_text<Number>(text);
  std::string_view digits = text;
  const bool negative = takes_sign && digits.starts_with('-');
  if (negative)
    digits.remove_prefix(1);
  if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) {
    check(!number && number.error() == error::invalid);
    return;
  }
  while (digits.size() > 1 && digits[0] == '0')
    digits.remove_prefix(1);
  const std::string_view most = negative ? negative_limit : limit;
  if (digits.size() > most.size() || (digits.size() == most.size() && digits > most)) {
    check(!number && number.error() == error::out_of_range);
    return;
  }
  check(number.has_value());
  const auto written = wide::text(*number);
  std::string_view back = written;
  if (negative && digits != "0") {
    check(back.starts_with('-'));
    back.remove_prefix(1);
  }
  check(back == digits);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  check_text<wide::uint128>(text, false, "340282366920938463463374607431768211455", "");
  check_text<wide::int128>(text, true, "170141183460469231731687303715884105727",
                           "170141183460469231731687303715884105728");
  check_text<wide::UInt<192>>(text, false,
                              "6277101735386680763835789423207666416102355444464034512895", "");
  check_text<wide::Int<192>>(text, true,
                             "3138550867693340381917894711603833208051177722232017256447",
                             "3138550867693340381917894711603833208051177722232017256448");
  return 0;
}
