// Fuzzes the number conversions two ways:
// - the input as a number's text: `to_double` agrees with glibc's strtod (correctly rounded) on
//   every text floating.hpp's grammar accepts and refuses every other text, `to_float` with strtof,
//   and `to_integer` with strtoll / strtoull where it succeeds, refusing a text with a byte that is
//   not a digit (after a leading `-` for a signed type); and `hex_to_integer` with std::from_chars
//   in base 16, `format_hex` writing it back;
// - the first eight bytes as a double's bits: `format_double` writes what std::to_chars
//   writes, within `max_double_chars`, and `to_double` reads it back to the same bits;
//   `format_fixed` with the ninth byte's fraction digits (up to 63) writes what glibc's
//   snprintf("%.*f") writes; `fixed` writes that below 1e17 and as "%.15g" from there; half
//   of the bits as a float's are written and read back; and the bits as integers are
//   written as std::to_chars writes them, each into an exact-size buffer.
// Nothing here throws: the conversions return values. The grammars and the refusals'
// errors are `charconv_fuzz_grammar.hpp`, unit-tested by `charconv_fuzz_check_test`.
#include "charconv_fuzz_grammar.hpp"
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/charconv/integer.hpp>

using namespace vtr::charconv;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

void check_text(std::string_view text) {
  const auto d = to_double(text);
  const std::string copy(text);
  if (!fuzz::double_grammar(text)) {
    check(!d.has_value() && d.error() == error::invalid);
  } else {
    const double reference = std::strtod(copy.c_str(), nullptr);
    if (d.has_value())
      check(std::bit_cast<std::uint64_t>(*d) == std::bit_cast<std::uint64_t>(reference));
    else
      check(d.error() == error::out_of_range && reference - reference != 0);
  }
  const auto f = to_float(text);
  check(d.has_value() || (!f.has_value() && f.error() == d.error()));
  if (d.has_value()) {
    const float reference = std::strtof(copy.c_str(), nullptr);
    if (f.has_value())
      check(std::bit_cast<std::uint32_t>(*f) == std::bit_cast<std::uint32_t>(reference));
    else
      check(f.error() == error::out_of_range && reference - reference != 0);
  }
  const auto i = to_integer<std::int64_t>(text);
  check(i.has_value() || i.error() == fuzz::integer_refusal(text, true));
  if (i.has_value()) {
    errno = 0;
    check(std::strtoll(copy.c_str(), nullptr, 10) == *i && errno == 0);
  }
  const auto u = to_integer<std::uint64_t>(text);
  check(u.has_value() || u.error() == fuzz::integer_refusal(text, false));
  if (u.has_value()) {
    errno = 0;
    check(std::strtoull(copy.c_str(), nullptr, 10) == *u && errno == 0);
  }
}

// `hex_to_integer` against std::from_chars, which takes the same digits (and a sign only
// for a signed type), and `format_hex` against std::to_chars.
template <class T>
void check_hex(std::string_view text) {
  const auto read = hex_to_integer<T>(text);
  T reference{};
  const auto end = std::from_chars(text.data(), text.data() + text.size(), reference, 16);
  if (end.ec == std::errc::invalid_argument || end.ptr != text.data() + text.size()) {
    check(!read.has_value() && read.error() == error::invalid);
    return;
  }
  if (end.ec == std::errc::result_out_of_range) {
    check(!read.has_value() && read.error() == error::out_of_range);
    return;
  }
  check(read.has_value() && *read == reference);
  char shortest[16];
  const auto written = std::to_chars(shortest, shortest + sizeof shortest, reference, 16);
  std::vector<char> out(static_cast<std::size_t>(written.ptr - shortest)); // exact size
  check(format_hex(reference, out) == out.size());
  check(std::string_view(out.data(), out.size()) == std::string_view(shortest, written.ptr));
  check(format_hex(reference, std::span<char>(out.data(), out.size() - 1)) == 0);
}

void check_double(double v) {
  if (v - v != 0) // NaN or infinity: format_double's precondition
    return;
  std::vector<char> out(max_double_chars); // exact size: ASan sees a write past it
  const std::size_t n =
      format_double(v, std::span<char, max_double_chars>(out.data(), max_double_chars));
  char reference[64];
  const auto r = std::to_chars(reference, reference + sizeof reference, v);
  check(std::string_view(out.data(), n) == std::string_view(reference, r.ptr));
  const auto back = to_double(std::string_view(out.data(), n));
  check(back.has_value() && std::bit_cast<std::uint64_t>(*back) == std::bit_cast<std::uint64_t>(v));
}

void check_float(float v) {
  if (v - v != 0)
    return;
  std::vector<char> out(max_float_chars); // exact size
  const std::size_t n =
      format_float(v, std::span<char, max_float_chars>(out.data(), max_float_chars));
  char reference[64];
  const auto r = std::to_chars(reference, reference + sizeof reference, v);
  check(std::string_view(out.data(), n) == std::string_view(reference, r.ptr));
  const auto back = to_float(std::string_view(out.data(), n));
  check(back.has_value() && std::bit_cast<std::uint32_t>(*back) == std::bit_cast<std::uint32_t>(v));
}

// `fixed` of any double, not finite ones too, against snprintf.
void check_fixed_text(double v, int places) {
  const auto text = fixed(v, places);
  check(text.size() <= text.capacity && text.c_str()[text.size()] == '\0');
  char reference[64];
  if (v < 1e17 && v > -1e17)
    std::snprintf(reference, sizeof reference, "%.*f", places, v);
  else
    std::snprintf(reference, sizeof reference, "%.15g", v);
  check(text == std::string_view(v != v ? "nan" : reference));
}

void check_fixed(double v, int digits) {
  std::string reference(max_fixed_chars(digits) + 1, '\0');
  reference.resize(static_cast<std::size_t>(
      std::snprintf(reference.data(), reference.size(), "%.*f", digits, v)));
  std::vector<char> out(reference.size()); // exact size
  check(format_fixed(v, digits, out) == out.size());
  check(std::string_view(out.data(), out.size()) == reference);
  if (!out.empty()) // one byte short writes nothing
    check(format_fixed(v, digits, std::span<char>(out.data(), out.size() - 1)) == 0);
}

template <class T>
void check_integer(T v) {
  char reference[32];
  const auto r = std::to_chars(reference, reference + sizeof reference, v);
  std::vector<char> out(max_integer_chars<T>);
  const std::size_t n = format_integer(v, out);
  check(std::string_view(out.data(), n) == std::string_view(reference, r.ptr));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::vector<char> text(data, data + size);
  check_text(std::string_view(text.data(), text.size()));
  check_hex<std::uint8_t>(std::string_view(text.data(), text.size()));
  check_hex<std::uint32_t>(std::string_view(text.data(), text.size()));
  check_hex<std::uint64_t>(std::string_view(text.data(), text.size()));
  if (size >= 8) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, data, 8);
    check_double(std::bit_cast<double>(bits));
    check_fixed(std::bit_cast<double>(bits), size > 8 ? data[8] % 64 : 0);
    check_fixed_text(std::bit_cast<double>(bits), size > 8 ? data[8] % (max_places + 1) : 0);
    check_float(std::bit_cast<float>(static_cast<std::uint32_t>(bits)));
    check_integer(bits);
    check_integer(static_cast<std::int64_t>(bits));
    check_integer(static_cast<std::int8_t>(bits));
    check_integer(static_cast<std::uint16_t>(bits));
  }
  return 0;
}
