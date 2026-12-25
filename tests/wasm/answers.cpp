// What the libraries of the wasm preset answer, as one text: compiled for WebAssembly it is
// what a page gets, and compiled for this machine it is what the page must get, byte for byte.
// A line has a name and a digest of the bits of many results, so that a difference says which
// function has it; the first two lines have the colors of a theme themselves.
#include <bit>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/color/convert.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/wasm/module.hpp>

namespace color = vtr::color;
namespace fmath = vtr::fmath;
namespace theme = vtr::theme;
using namespace vtr::theme::roles;

namespace {

constinit vtr::wasm::text_buffer<4096> shared;
constinit std::size_t written = 0;

void add(std::string_view more) {
  VTR_ASSERT(more.size() <= shared.size() - written);
  more.copy(shared.data() + written, more.size());
  written += more.size();
}
template <class T>
void add_hex(T value, int digits) {
  char out[16];
  add({out, vtr::charconv::format_hex(value, out, digits)});
}

// FNV-1a.
class digest {
public:
  void add(std::uint64_t word) noexcept {
    for (int i = 0; i < 64; i += 8)
      add_byte(static_cast<unsigned char>(word >> i));
  }
  void add(double value) noexcept { add(std::bit_cast<std::uint64_t>(value)); }
  void add(std::string_view words) noexcept {
    for (const char c : words)
      add_byte(static_cast<unsigned char>(c));
  }
  std::uint64_t value() const noexcept { return now_; }

private:
  void add_byte(unsigned char byte) noexcept { now_ = (now_ ^ byte) * 0x100000001b3; }
  std::uint64_t now_ = 0xcbf29ce484222325;
};
void add_line(std::string_view name, const digest& of) {
  add(name);
  add(" ");
  add_hex(of.value(), 16);
  add("\n");
}

// The same numbers everywhere (splitmix64).
class numbers {
public:
  std::uint64_t next() noexcept {
    std::uint64_t z = state_ += 0x9e3779b97f4a7c15;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
    z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
    return z ^ (z >> 31);
  }
  double unit() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53; } // 0 to 1
  double between(double low, double high) noexcept { return low + (high - low) * unit(); }

private:
  std::uint64_t state_ = 0;
};

template <class F>
void add_function(std::string_view name, double low, double high, F of) {
  constexpr int count = 4000;
  digest all;
  numbers from;
  for (int i = 0; i < count; ++i)
    all.add(of(from.between(low, high)));
  add_line(name, all);
}

void add_fmath() {
  add_function("exp", -700, 700, [](double x) { return fmath::exp(x); });
  add_function("log", 0, 1e6, [](double x) { return fmath::log(x); });
  add_function("sqrt", 0, 1e9, [](double x) { return fmath::sqrt(x); });
  add_function("cbrt", -100, 100, [](double x) { return fmath::cbrt(x); });
  add_function("sin", -1000, 1000, [](double x) { return fmath::sin(x); });
  // The reduction by 2 / pi in 256 bits, for which the compiler calls __multi3.
  add_function("sin far", -1e300, 1e300, [](double x) { return fmath::sin(x); });
  add_function("cos", -1000, 1000, [](double x) { return fmath::cos(x); });
  add_function("atan2", -10, 10, [](double x) { return fmath::atan2(x, 3 - x); });
  add_function("hypot", -10, 10, [](double x) { return fmath::hypot(x, 1 + x * x); });
  add_function("pow", 0, 20, [](double x) { return fmath::pow(x, 2.4); });
}

// To a space and back.
template <class Space>
void add_space(std::string_view name) {
  constexpr int count = 1000;
  digest all;
  numbers from;
  for (int i = 0; i < count; ++i) {
    const color::color<color::srgb, double> here{{from.unit(), from.unit(), from.unit()}};
    const auto there = color::convert<Space>(here);
    const auto back = color::convert<color::srgb>(there);
    for (int c = 0; c < 3; ++c) {
      all.add(there.c[c]);
      all.add(back.c[c]);
    }
  }
  add_line(name, all);
}

void add_text() {
  constexpr int count = 2000;
  digest shortest, whole;
  numbers from;
  for (int i = 0; i < count; ++i) {
    char out[vtr::charconv::max_double_chars];
    const std::uint64_t bits = from.next();
    if (const double value = std::bit_cast<double>(bits); fmath::isfinite(value))
      shortest.add(std::string_view(out, vtr::charconv::format_double(value, out)));
    whole.add(std::string_view(out, vtr::charconv::format_integer(bits, out)));
  }
  add_line("double as text", shortest);
  add_line("integer as text", whole);
}

// `count` brands: their colors in both modes, everything that is said of them, and the sheets.
// `full` has more contrast, and a track with six lanes that keep clear of three statuses.
void add_themes(std::string_view name, bool full, int count) {
  constexpr theme::role track{"track"};
  constexpr theme::role_set lane{"lane", 6};
  static constinit char sheet[8192];
  static constinit theme::recipe look;
  digest colors, said, sheets;
  numbers from;
  for (int i = 0; i < count; ++i) {
    look = theme::from(theme::hex(static_cast<std::uint32_t>(from.next() >> 40)));
    if (full)
      look =
          look.contrast(theme::level::high)
              .add(track, theme::mix(surface, text, 0.08).carries(text_soft))
              .add(lane, theme::distinct().clear_of({success, warning, danger}).readable_on(track));
    const auto both = theme::derive(look);
    for (const theme::palette* one : {&both.in_light, &both.in_dark}) {
      for (int at = 0; at < one->count; ++at)
        colors.add(std::uint64_t{one->value[at].code});
      for (const auto& report : {theme::check(look, *one), theme::remarks(look, *one)})
        for (const theme::finding& each : report)
          said.add(theme::describe(each).view());
    }
    const std::size_t length = theme::write_css(sheet, both.in_light, both.in_dark);
    VTR_ASSERT(length <= sizeof sheet);
    sheets.add(std::string_view(sheet, length));
  }
  add(name);
  add_line(", colors", colors);
  add(name);
  add_line(", findings", said);
  add(name);
  add_line(", sheets", sheets);
}

} // namespace

VTR_WASM_TEXT(shared)

VTR_WASM_EXPORT(answers) unsigned answers() {
  written = 0;
  const auto both = theme::derive(theme::from(0x6d28d9));
  for (const theme::mode shown : {theme::light, theme::dark}) {
    add(shown == theme::light ? "light" : "dark");
    const theme::palette& one = shown == theme::light ? both.in_light : both.in_dark;
    for (int i = 0; i < one.count; ++i) {
      add(" ");
      add_hex(one.value[i].code, 6);
    }
    add("\n");
  }
  add_fmath();
  add_space<color::srgb_linear>("linear sRGB");
  add_space<color::oklab>("Oklab");
  add_space<color::oklch>("Oklch");
  add_space<color::display_p3>("Display P3");
  add_text();
  add_themes("300 themes", false, 300);
  add_themes("50 full themes", true, 50);
  return static_cast<unsigned>(written);
}

#ifndef __wasm__
#include <cstdio>
int main() {
  const unsigned length = answers();
  return std::fwrite(shared.data(), 1, length, stdout) == length ? 0 : 1;
}
#endif
