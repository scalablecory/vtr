// What a theme costs a program that makes one while it runs: a color picker derives and checks
// on every move of the pointer.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/unrounded.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

namespace {
constexpr theme::role track{"track"};
constexpr theme::role_set lane{"lane", 8};

// The next brand color of a drag through the cube.
std::uint32_t next(std::uint32_t code) { return (code + 0x010307) & 0xffffff; }
} // namespace

BENCHMARK("theme: derive, one mode", n) {
  std::uint32_t code = 0x6d28d9;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto colors = theme::derive(theme::from(theme::hex(code)), theme::dark);
    vtr::bench::do_not_optimize(colors);
    code = next(code);
  }
}

BENCHMARK("theme: derive_unrounded, both modes", n) {
  std::uint32_t code = 0x6d28d9;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto colors = theme::derive_unrounded(theme::from(theme::hex(code)));
    vtr::bench::do_not_optimize(colors);
    code = next(code);
  }
}

// Of a color that only P3 has, and of one that only Rec. 2020 has: two themes, and three.
BENCHMARK("theme: derive_wide for P3, both modes", n) {
  double hue = 140;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto colors = theme::derive_wide(theme::from(theme::oklch(0.7, 0.24, hue)));
    vtr::bench::do_not_optimize(colors);
    hue = hue < 150 ? hue + 0.1 : 140;
  }
}

BENCHMARK("theme: derive_wide for Rec. 2020, both modes", n) {
  double hue = 150;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto colors = theme::derive_wide(theme::from(theme::oklch(0.7, 0.29, hue)));
    vtr::bench::do_not_optimize(colors);
    hue = hue < 160 ? hue + 0.1 : 150;
  }
}

BENCHMARK("theme: check, one mode", n) {
  const auto look = theme::from(0x6d28d9);
  auto colors = theme::derive(look, theme::dark);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(colors);
    const auto found = theme::check(look, colors);
    vtr::bench::do_not_optimize(found);
  }
}

BENCHMARK("theme: derive with a track and 8 categories, both modes", n) {
  std::uint32_t code = 0x6d28d9;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto look = theme::from(theme::hex(code))
                          .add(track, theme::mix(surface, text, 0.08))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks));
    const auto colors = theme::derive(look);
    vtr::bench::do_not_optimize(colors);
    code = next(code);
  }
}

VTR_BENCH_MAIN
