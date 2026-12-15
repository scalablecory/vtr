// charconv's double conversions on the image's own arithmetic, booted under QEMU on every
// no-OS profile: on RV32 and Cortex-M a double is soft float and the decimal's 64-bit
// divisions are libgcc calls, neither of which a host test runs. The cases and their
// answers come from exact rational arithmetic at build time (`charconv_cases.py`):
// to_double's bits or refusal for each text, format_double's text for each double (and
// that it reads back to the same bits), format_fixed's text. Prints "charconv values ok"
// and the counts, or each mismatch and a failure line.
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/charconv/floating.hpp>
#include <vtr/platform/platform.hpp>

namespace {

// A text and what to_double returns for it: `bits`, or out_of_range when `overflows`.
struct read_case {
  const char* text;
  std::uint64_t bits;
  bool overflows;
};

// A double and the text format_double writes for it.
struct write_case {
  std::uint64_t bits;
  const char* text;
};

// A double, a count of fraction digits and the text format_fixed writes.
struct fixed_case {
  std::uint64_t bits;
  int digits;
  const char* text;
};

#include "charconv_cases.inc"

// A NUL-terminated copy of a view's first bytes, for the console's `%s` (it takes no
// precision): a read's text may run past 800 bytes.
struct shown {
  char text[64];
  explicit shown(std::string_view view) {
    const std::size_t n = view.size() < sizeof text - 1 ? view.size() : sizeof text - 1;
    for (std::size_t i = 0; i < n; ++i)
      text[i] = view[i];
    text[n] = '\0';
  }
};

// The bits of a double in hexadecimal, as the cases write them.
shown hex(std::uint64_t bits) {
  char out[16];
  for (int i = 15; i >= 0; --i, bits >>= 4)
    out[i] = "0123456789abcdef"[bits & 15];
  return shown(std::string_view(out, sizeof out));
}

void report(const char* what, std::string_view input, std::string_view got) {
  vtr::platform::print("charconv %s mismatch: %s -> %s\n", what, shown(input).text,
                       shown(got).text);
}

int check_reads() {
  int bad = 0;
  for (const read_case& c : read_cases) {
    const auto got = vtr::charconv::to_double(c.text);
    const bool ok = c.overflows
                        ? !got.has_value() && got.error() == vtr::charconv::error::out_of_range
                        : got.has_value() && std::bit_cast<std::uint64_t>(*got) == c.bits;
    if (!ok) {
      ++bad;
      report("read", c.text,
             got.has_value() ? hex(std::bit_cast<std::uint64_t>(*got)).text : "a refusal");
      vtr::platform::print("charconv read wanted %s\n", hex(c.bits).text);
    }
  }
  return bad;
}

int check_writes() {
  int bad = 0;
  for (const write_case& c : write_cases) {
    char out[vtr::charconv::max_double_chars];
    const double value = std::bit_cast<double>(c.bits);
    const std::string_view text(out, vtr::charconv::format_double(value, out));
    const auto back = vtr::charconv::to_double(text);
    if (text != c.text || !back.has_value() || std::bit_cast<std::uint64_t>(*back) != c.bits) {
      ++bad;
      report("write", c.text, text);
    }
  }
  return bad;
}

int check_fixed() {
  int bad = 0;
  for (const fixed_case& c : fixed_cases) {
    char out[64];
    const std::size_t n =
        vtr::charconv::format_fixed(std::bit_cast<double>(c.bits), c.digits, std::span<char>(out));
    if (std::string_view(out, n) != c.text) {
      ++bad;
      report("fixed", c.text, std::string_view(out, n));
    }
  }
  return bad;
}

} // namespace

int vtr::platform::app_main() noexcept {
  const int bad = check_reads() + check_writes() + check_fixed();
  if (bad != 0) {
    platform::print("charconv values FAILED: %d mismatches\n", bad);
    return 1;
  }
  platform::print("charconv values ok: %d reads, %d writes, %d fixed\n",
                  static_cast<int>(std::size(read_cases)), static_cast<int>(std::size(write_cases)),
                  static_cast<int>(std::size(fixed_cases)));
  return 0;
}
