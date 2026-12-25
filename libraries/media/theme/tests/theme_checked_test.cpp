// A theme that is hard for the compiler (checked.hpp): the steps of a search, which it takes
// apart to stay below its limit, end where the running program's end. In a program of its own,
// since a changed rule can keep this theme from compiling at all.
#include <vtr/testing/testing.hpp>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/derive.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

namespace {
constexpr theme::role_set many{"many", 12};
constexpr auto full =
    theme::from(0x103b3a)
        .contrast(theme::level::high)
        .add(many, theme::distinct()
                       .clear_of({danger, success, warning, info, accent, second, brand, partner})
                       .readable_on(surface));
constexpr theme::checked<full> colors;
} // namespace

TEST_CASE("the compiler finds the room for a crowded set that the running program finds") {
  const auto now = theme::derive(full);
  for (const theme::mode shown : {theme::light, theme::dark}) {
    const theme::palette &compiled = colors.in_light.colors, &night = colors.in_dark.colors;
    const theme::palette& one = shown == theme::light ? compiled : night;
    REQUIRE(one.count == now[shown].count);
    for (int i = 0; i < one.count; ++i)
      CHECK_EQ(one.value[i].code, now[shown].value[i].code);
  }
}
