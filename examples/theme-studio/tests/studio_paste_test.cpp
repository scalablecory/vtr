// A snippet read back (studio/paste.hpp): every one that the studio writes, however a person
// laid it out since, and for any other text the line and the reason.
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>

#include "../fuzz/check_paste.hpp"
#include "../studio/color_text.hpp"
#include "../studio/names.hpp"
#include "recipes.hpp"

namespace {
// Through a copy of exactly its size, so that a read past the end shows under ASan.
studio::pasted paste(std::string_view text) {
  const auto copy = std::make_unique<char[]>(text.size());
  std::memcpy(copy.get(), text.data(), text.size());
  return studio::read_snippet({copy.get(), text.size()});
}
std::string replaced(std::string_view text, std::string_view from, std::string_view to) {
  std::string out(text);
  const std::size_t at = out.find(from);
  REQUIRE(at != out.npos);
  return out.replace(at, from.size(), to);
}

// Each kind of line that a snippet has. The reason that a test expects names a line of it.
constexpr std::string_view whole = R"(#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role_set series{"series", 5};

constexpr auto look = theme::from(0x6d28d9)
    .partner(theme::harmony::triad)
    .contrast(theme::level::high)
    .with(theme::dark, accent, 0x8044f2)
    .with(text_soft, 0x555555)
    .add(series, theme::distinct()
        .clear_of({success, warning, danger, info})
        .readable_on(surface, theme::for_marks))
    .exempt(accent, danger)
    .expect(0x1234abcd);
constexpr theme::checked<look> colors;
)";
constexpr std::string_view whole_as_link =
    "seed=6d28d9&harmony=triad&contrast=high&dark.accent=8044f2&both.text-soft=555555&series=5"
    "&leave=accent.danger&pin=1&made=1234abcd";

std::string link_of(const studio::pasted& read) {
  if (read.why.length != 0)
    return "line " + std::to_string(read.line) + ": " + std::string(read.why.view());
  return std::string(studio::write_link(read.read.what, read.read.made).view());
}
} // namespace

TEST_CASE("paste: every snippet that the studio writes gives its design back") {
  for (const recipe_of& each : recipes) {
    auto read = studio::read_link(each.link);
    REQUIRE(read.has_value());
    for (const char way : each.ways)
      CHECK(go(read->what, way));
    const std::uint32_t made = studio::theme::fingerprint(read->what.look);
    const auto written = studio::write_snippet(read->what, made, false);
    studio::pasted back = paste(written.view());
    CHECK_EQ(back.why.view(), std::string_view());
    // How the style sheet is written is in no snippet.
    back.read.what.unrounded = read->what.unrounded;
    back.read.what.no_pixel = read->what.no_pixel;
    back.read.what.rec2020_on_hdr = read->what.rec2020_on_hdr;
    CHECK_EQ(studio::write_link(back.read.what, made).view(),
             studio::write_link(read->what, made).view());
    CHECK_EQ(back.read.made, read->what.pinned ? made : 0u);
    CHECK(check_paste(written.view()).empty());
  }
}

TEST_CASE("paste: comments, other spaces, other names and more includes do no harm") {
  CHECK_EQ(link_of(paste(whole)), whole_as_link);
  std::string other =
      "#pragma once\n#include <cstdint>\n// our colors, see theme::from(0x000000)\n";
  other += replaced(whole, "constexpr auto look", "inline constexpr auto\r\n\tbrand_2");
  other = replaced(other, "checked<look> colors", "checked < brand_2 /* the\n look */ > palette");
  other = replaced(other, "    .partner(", ".  partner (");
  other = replaced(other, "0x8044f2", "0X8044F2");
  CHECK_EQ(link_of(paste(other)), whole_as_link);
  // The line of colors is not needed: the theme is whole without it.
  CHECK_EQ(link_of(paste("constexpr auto look = theme::from(0x0f766e);")).substr(0, 11),
           "seed=0f766e");
}

TEST_CASE("paste: a snippet can have colors beyond sRGB, as the library takes them") {
  const std::string text = R"(constexpr auto look = theme::from(theme::p3(0x00c26e))
    .partner(theme::rec2020(0x20c04a))
    .with(theme::dark, accent, theme::oklch(0.71474, 0.23756, 43.517));)";
  CHECK_EQ(link_of(paste(text)).substr(0, 129),
           "seed=oklch-0.70165-0.22602-158.12&second=oklch-0.69989-0.31889-158.136"
           "&dark.accent=oklch-0.71474-0.23756-43.517&made=00000000");
  CHECK(link_of(paste(replaced(text, "p3(0x00c26e)", "p3(0x00c26)"))).starts_with("line 1: "));
  CHECK(link_of(paste(replaced(text, "0.71474, ", "0.71474 "))).starts_with("line 3: "));
  CHECK(link_of(paste(replaced(text, "0.23756", "0.93756"))).starts_with("line 3: "));
}

namespace {
// The color of a text as the studio holds it, or nothing.
std::string held(std::string_view text, studio::rec2020_curve curve = {}) {
  const auto copy = std::make_unique<char[]>(text.size());
  std::memcpy(copy.get(), text.data(), text.size());
  const auto read = studio::read_color({copy.get(), text.size()}, curve);
  return read ? std::string(read->css().view()) : std::string();
}
} // namespace

TEST_CASE("color text: a color as a person has it, in every way that one is written") {
  for (const char* text : {"6d28d9", "#6d28d9", "0x6D28D9", " #6D28D9 "})
    CHECK_EQ(held(text), "#6d28d9");
  CHECK_EQ(held("#62d"), "#6622dd");
  constexpr std::string_view green = "oklch(0.70165 0.22602 158.12)";
  for (const char* text :
       {"p3 00c26e", "P3 #00C26E", "theme::p3(0x00c26e)", "oklch(0.70165 0.22602 158.12)",
        "oklch(70.165% 0.22602 158.12)", "theme::oklch(0.70165, 0.22602, 158.12)",
        "color(display-p3 0 0.760784 0.431373)", "color( display-p3 0% 76.0784% 43.1373% )"})
    CHECK_EQ(held(text), green);
  CHECK_EQ(held("rec2020 20c04a"), "oklch(0.69989 0.31889 158.136)");
  CHECK_EQ(held("theme::rec2020(0x20c04a)"), "oklch(0.69989 0.31889 158.136)");
}

TEST_CASE("color text: what is no color, or is beyond Rec. 2020, is none") {
  for (const char* text : {"",
                           " ",
                           "#",
                           "6d28d",
                           "6d28d9f",
                           "p3 00c26",
                           "p3 00c26e0",
                           "p300c26e",
                           "theme::p3(00c26e)",
                           "theme::p3(0x00c26e",
                           "theme::p3(0x00c26e))",
                           "oklch(0.7 0.2)",
                           "oklch(0.7 0.2 158",
                           "oklch(0.7, 0.2, 158)",
                           "theme::oklch(0.7 0.2 158)",
                           "oklch(0.7 0.2 158) x",
                           "oklch(0.7 0.2 158 / 0.5)",
                           "oklch(nan 0.2 158)",
                           "oklch(1e999 0.2 158)",
                           "oklch(0.7 0.9 158)",
                           "oklch(-1 0.2 158)",
                           "color(display-p3 0 1)",
                           "color(xyz 0 0 0)",
                           "color(rec2020 0 1.2 0)",
                           "theme::color(srgb 0 0 0)",
                           "red",
                           "\xff\xff\xff"})
    CHECK_EQ(held(text), "");
}

TEST_CASE("color text: rec2020 is read by the curve that the browser has for it") {
  const std::string camera = held("color(rec2020 0.1 0.5 0.3)");
  const std::string gamma = held("color(rec2020 0.1 0.5 0.3)", studio::rec2020_curve::gamma24);
  CHECK(!camera.empty());
  CHECK(!gamma.empty());
  CHECK(camera != gamma);
  const auto half = [](studio::rec2020_curve curve) {
    const auto read = studio::read_color("color(rec2020 0.5 0.5 0.5)", curve);
    return read ? read->value.code & 255 : 0;
  };
  CHECK_EQ(half(studio::rec2020_curve::camera), 0x8bu);
  CHECK_EQ(half(studio::rec2020_curve::gamma24), 0x78u);
}

TEST_CASE("paste: what is no snippet is refused with its line and why") {
  constexpr struct {
    std::string_view from, to, answer;
  } cases[] = {
      {"0x6d28d9", "0x6d28d", "line 8: Here should be a color like 0x6d28d9, not '0x6d28d'."},
      {"0x6d28d9", "0x6d28d9ff", "line 8: Here should be a color like 0x6d28d9, not '0x6d28d9ff'."},
      {"0x6d28d9", "brand", "line 8: Here should be a color like 0x6d28d9, not 'brand'."},
      {"accent, 0x8044f2", "accnt, 0x8044f2", "line 11: The studio has no part named 'accnt'."},
      {".with(text_soft", ".shade(text_soft",
       "line 12: The studio cannot show 'shade', so it does not take it."},
      {"harmony::triad", "harmony::square",
       "line 9: Here should be analogous, triad or complement, not 'square'."},
      {"level::high", "level::standard", "line 10: Here should be 'high', not 'standard'."},
      {"theme::dark", "theme::dim", "line 11: Here should be light or dark, not 'dim'."},
      {"\"series\", 5", "\"series\", 9", "line 6: Here should be a number from 2 to 8, not '9'."},
      {"\"series\", 5", "\"lanes\", 5", "line 6: Here should be '\"series\"', not '\"lanes\"'."},
      {"info})", "info, accent})", "line 14: Here should be '}', not ','."},
      {".with(text_soft, 0x555555)", ".with(theme::dark, accent, 0x555555)",
       "line 12: This part cannot have this color: it has one already, or the theme is full."},
      {".contrast(theme::level::high)", ".partner(0x112233)",
       "line 10: This theme has its second color already."},
      {".partner(theme::harmony::triad)", ".contrast(theme::level::high)",
       "line 10: The contrast is set already."},
      {".exempt(accent, danger)", ".expect(0x1234abcd)",
       "line 17: The fingerprint is there already."},
      {"0x1234abcd", "0x1234", "line 17: Here should be a fingerprint of 8 digits, not '0x1234'."},
      {"constexpr theme::role_set series{\"series\", 5};", "",
       "line 13: The studio adds one set, series, that is declared above the theme."},
      {"0x1234abcd);", "0x1234abcd)",
       "line 18: Here should be a call like .with(...), or ';', not 'constexpr'."},
      {"constexpr auto look", "auto look", "line 8: The studio's C++ has no 'auto' here."},
      {"checked<look>", "checked<other>", "line 18: Here should be 'look', not 'other'."},
      {"#include <vtr/theme/checked.hpp>", "#define accent 1",
       "line 1: No snippet has '#define accent 1'."},
      {"constexpr theme::checked<look> colors;", "constexpr auto two = theme::from(0x112233);",
       "line 18: This is a second theme: the studio takes one."},
      {"constexpr theme::checked<look> colors;", "int main() { return 0; }",
       "line 18: The studio's C++ has no 'int' here."},
      {"\"series\", 5", "\"series, 5", "line 6: Here should be '\"series\"', not '\"'."},
  };
  for (const auto& each : cases)
    CHECK_EQ(link_of(paste(replaced(whole, each.from, each.to))), each.answer);
  CHECK_EQ(link_of(paste("")), "line 1: There is no theme here: it begins with theme::from(...).");
  for (const char* sheet : {"\n\n:root { --accent: #6d28d9; }", "\n/* */\n@media print {}"})
    CHECK_EQ(link_of(paste(sheet)),
             "line 3: This is a style sheet. The studio reads the C++ that it wrote.");
  CHECK_EQ(link_of(paste("constexpr theme::checked<look> colors;")),
           "line 1: The theme has to come first: a line with theme::from(...).");
  const std::string set = "constexpr theme::role_set series{\"series\", 3};\n";
  CHECK_EQ(link_of(paste(set + "constexpr auto look = theme::from(0x6d28d9);")),
           "line 2: The chart's colors, series, are not added to the theme.");
  CHECK_EQ(link_of(paste(set + set)), "line 2: This theme has its chart colors already.");
  CHECK_EQ(link_of(paste("constexpr auto look = theme::from(0x6d28d9)\n.exempt(series, danger);")),
           "line 2: A pair names series, and the theme has no such colors.");
}

TEST_CASE("paste: a third color is read as it is written, and refused where there can be none") {
  const std::string first = "constexpr auto look = theme::from(0x6d28d9)\n";
  constexpr struct {
    std::string_view calls, answer;
  } cases[] = {
      {".third();", "seed=6d28d9&third=found&made=00000000"},
      {".third(0x00c26e);", "seed=6d28d9&third=00c26e&made=00000000"},
      {".third(theme::p3(0x00c26e));",
       "seed=6d28d9&third=oklch-0.70165-0.22602-158.12&made=00000000"},
      // The order is the person's: the harmony may come after.
      {".third()\n.partner(theme::harmony::triad)\n.with(third, 0x112233)\n"
       ".exempt(third, other_partner);",
       "seed=6d28d9&harmony=triad&third=found&both.third=112233&leave=third.other-partner"
       "&made=00000000"},
      {".partner(theme::harmony::complement)\n.third(0x00c26e);",
       "seed=6d28d9&harmony=opposite&third=00c26e&made=00000000"},
      {".partner(0x0ea5e9)\n.third();", "seed=6d28d9&second=0ea5e9&third=found&made=00000000"},
      {".third()\n.third(0x00c26e);", "line 3: This theme has its third color already."},
      {".third(0x00c26e)\n.third();", "line 3: This theme has its third color already."},
      {".third(0x00c26);", "line 2: Here should be a color like 0x6d28d9, not '0x00c26'."},
      {".third(;", "line 2: Here should be a color like 0x6d28d9, not ';'."},
      {".third()\n.partner(theme::harmony::complement);",
       "line 3: This harmony, complement, has no third color to find: .third(0x...) gives one."},
      {".with(third_text, 0x112233);",
       "line 2: A line names the third color, and the theme has none: it needs .third()."},
      {".exempt(accent, third);",
       "line 2: A line names the third color, and the theme has none: it needs .third()."},
  };
  for (const auto& each : cases) {
    const std::string text = first + std::string(each.calls);
    CHECK_EQ(link_of(paste(text)), each.answer);
    CHECK(check_paste(text).empty());
  }
}

TEST_CASE("paste: a snippet that is cut off is refused, unless what is left is a theme") {
  const std::size_t enough = whole.find("0x1234abcd);") + 12; // the theme's own end
  for (std::size_t length = 0; length < whole.size(); ++length) {
    const std::string_view part = whole.substr(0, length);
    CHECK(check_paste(part).empty());
    const bool ends_well = length == enough || length == enough + 1 || length == whole.size() - 1;
    CHECK_EQ(paste(part).why.length == 0, ends_well);
  }
}

TEST_CASE("paste: bytes that no snippet has are not repeated, and a long word is cut") {
  CHECK_EQ(link_of(paste("constexpr auto look = theme::from(\xff\x01\x80);")),
           "line 1: Here should be a color like 0x6d28d9, not a character that no snippet has.");
  const std::string word(5000, 'x');
  CHECK_EQ(link_of(paste(word)),
           "line 1: The studio's C++ has no '" + word.substr(0, 32) + "...' here.");
  CHECK_EQ(link_of(paste("/* " + word)),
           "line 1: There is no theme here: it begins with theme::from(...).");
  CHECK(check_paste(std::string_view("\0\0{", 3)).empty());
}

TEST_CASE("paste: a theme takes as many colors as a recipe holds, and no more") {
  std::string text = "constexpr auto look = theme::from(0x6d28d9).third()\n";
  int taken = 0;
  for (const char* form : {"", "theme::light, ", "theme::dark, "})
    for (const studio::named_role& each : studio::named_roles) {
      std::string name(each.who.name);
      for (char& c : name)
        c = c == '-' ? '_' : c;
      text += ".with(" + (form + name) + ", 0x123456)\n";
      const studio::pasted read = paste(text + ";");
      if (read.why.length != 0) {
        CHECK_EQ(read.line, taken + 2);
        CHECK(read.why.view().ends_with("or the theme is full."));
        CHECK(check_paste(text + ";").empty());
        CHECK_EQ(taken, studio::theme::recipe{}.replacements.most);
        return;
      }
      ++taken;
    }
  CHECK(false); // it took every role
}
