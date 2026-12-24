// A theme as a style sheet (css.hpp): the text for each role, the choice of roles, buffers
// that are too small, and that the compiler and the running program write the same.
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

namespace {
constexpr theme::role_set lane{"lane", 12};
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::mix(surface, accent, 0.5));
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;

// What `write` gives in a heap buffer of exactly `size`.
template <class Write>
std::string in_room(std::size_t size, Write write) {
  const std::unique_ptr<char[]> room(new char[size]);
  const std::size_t length = write(std::span<char>(room.get(), size));
  return {room.get(), length < size ? length : size};
}
std::size_t times(std::string_view in, std::string_view what) {
  std::size_t count = 0;
  for (std::size_t at = in.find(what); at != std::string_view::npos; at = in.find(what, at + 1))
    ++count;
  return count;
}
} // namespace

TEST_CASE("a sheet has the light colors, and the dark ones where the reader prefers them") {
  constexpr std::string_view sheet = theme::css_sheet<day, night, ground, on_accent>;
  CHECK_EQ(sheet, ":root{color-scheme:light dark;--ground:#f6f5fa;--on-accent:#ffffff;}\n"
                  "@media(prefers-color-scheme:dark){:root{--ground:#0e0d14;--on-accent:#ffffff;"
                  "}}\n");
}

TEST_CASE("a sheet with no choice of roles has every color of both themes once") {
  constexpr std::string_view sheet = theme::css_sheet<day, night>;
  for (int i = 0; i < day.colors.count; ++i) {
    std::string property = "--" + std::string(day.colors.who[i].name);
    if (day.colors.who[i].member >= 0)
      property += "-" + std::to_string(day.colors.who[i].member);
    CHECK_EQ(times(sheet, property + ":"), std::size_t{2});
    CHECK_EQ(times(sheet, property + ":" + day.colors.value[i].css().c_str() + ";") > 0, true);
  }
}

TEST_CASE("a set brings all its members, and a member itself") {
  constexpr std::string_view all = theme::css_sheet<day, night, lane>;
  CHECK_EQ(times(all, "--lane-"), std::size_t{24});
  CHECK_EQ(times(all, "--lane-11:"), std::size_t{2});
  const theme::role one[] = {lane[1]};
  const auto written = in_room(
      200, [&](std::span<char> out) { return theme::write_css_properties(out, day.colors, one); });
  CHECK_EQ(written, "--lane-1:" + std::string(day[lane[1]].css().c_str()) + ";");
}

TEST_CASE("the running program writes the sheet that the compiler wrote") {
  const std::string_view known = theme::css_sheet<day, night>;
  const auto written = in_room(known.size(), [](std::span<char> out) {
    return theme::write_css(out, day.colors, night.colors);
  });
  CHECK(written == known);
}

TEST_CASE("a buffer that is too small holds the beginning, and the length is of the whole") {
  const std::string_view known = theme::css_sheet<day, night>;
  for (const std::size_t size :
       {std::size_t{0}, std::size_t{1}, std::size_t{40}, known.size() - 1}) {
    std::size_t length = 0;
    const auto written = in_room(size, [&](std::span<char> out) {
      return length = theme::write_css(out, day.colors, night.colors);
    });
    CHECK_EQ(length, known.size());
    CHECK(written == known.substr(0, size));
  }
}

TEST_CASE("a role that a theme does not have writes nothing") {
  const theme::role none[] = {theme::role{"stranger"}};
  CHECK_EQ(theme::write_css_properties({}, day.colors, none), std::size_t{0});
}
