// A theme that the compiler has worked out (checked.hpp) has the colors that the running
// program derives. In a program of its own, since a changed rule can keep these themes from
// compiling at all.
#include <cstdint>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/derive.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;
using theme::dark, theme::hex, theme::light;

namespace {
constexpr theme::role track{"track"};
constexpr theme::role_set lane{"lane", 6}, many{"many", 12};

constexpr auto usual =
    theme::from(0x6d28d9)
        .add(track, theme::mix(surface, text, 0.08))
        .add(lane, theme::categories().clear_of(danger).readable_on(track, theme::for_marks));
constexpr theme::checked<usual> colors;
constexpr theme::checked<usual, dark> night;

// The search for its colors, which the compiler takes apart to stay below its limit, does not
// end at the first try.
constexpr auto crowded =
    theme::from(0x103b3a)
        .contrast(theme::level::high)
        .add(many, theme::distinct()
                       .clear_of({danger, success, warning, info, accent, second, brand, partner})
                       .readable_on(surface));
constexpr theme::checked<crowded> crowded_colors;

int differing(const theme::palette& one, const theme::palette& other) {
  REQUIRE(one.count == other.count);
  int out = 0;
  for (int i = 0; i < one.count; ++i)
    out += one.value[i] != other.value[i];
  return out;
}
// Derived with a seed out of the compiler's sight.
theme::by_mode<theme::palette> derived(theme::recipe look, std::uint32_t seed) {
  volatile std::uint32_t hidden = seed;
  look.seed = hex(std::uint32_t{hidden});
  return theme::derive(look);
}
} // namespace

TEST_CASE("the compiler and the running program derive the same colors") {
  const auto now = derived(usual, 0x6d28d9);
  CHECK_EQ(differing(colors.in_light.colors, now[light]), 0);
  CHECK_EQ(differing(colors.in_dark.colors, now[dark]), 0);
  CHECK_EQ(differing(night.colors, now[dark]), 0);
}

TEST_CASE("a color, a set and one mode alone are read from what was derived") {
  const auto now = derived(usual, 0x6d28d9);
  CHECK(night[lane[3]] == now[dark].find(lane[3]));
  for (const theme::mode shown : {light, dark}) {
    CHECK(colors[lane[3]][shown] == now[shown].find(lane[3]));
    int member = 0;
    for (const hex each : colors.all<lane>()[shown])
      CHECK(each == now[shown].find(lane[member++]));
    CHECK_EQ(member, lane.count);
  }
}

TEST_CASE("the compiler finds the room for a crowded set that the running program finds") {
  const auto now = derived(crowded, 0x103b3a);
  CHECK_EQ(differing(crowded_colors.in_light.colors, now[light]), 0);
  CHECK_EQ(differing(crowded_colors.in_dark.colors, now[dark]), 0);
}
