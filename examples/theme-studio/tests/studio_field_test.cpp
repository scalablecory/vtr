// The field of colors (studio/field.hpp): no edge that an eye finds, inside what the screen has,
// and every sRGB color reachable from the knob and the sliders.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <vtr/color/format.hpp>
#include <vtr/testing/testing.hpp>

#include "../studio/field.hpp"
#include "../studio/outline.hpp"
#include "../studio/view.hpp"

namespace {
namespace color = vtr::color;
namespace theme = vtr::theme;
using studio::color_field;
using studio::screen;

constexpr screen every_gamut[] = {screen::srgb, screen::p3, screen::rec2020};
struct on_less { // a field of more colors than the screen has
  screen of, on;
};
constexpr on_less wider_fields[] = {
    {screen::p3, screen::srgb}, {screen::rec2020, screen::srgb}, {screen::rec2020, screen::p3}};
constexpr int wide = color_field::wide, high = color_field::high;
using lab = std::array<double, 3>;

double apart(const lab& a, const lab& b) {
  return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// The pixels as Oklab: of the field of the screen's own colors, or of a wider one.
std::vector<lab> drawn(color_field& field, screen on, double strength,
                       theme::vision who = theme::vision::normal, screen of = screen::srgb) {
  of = std::max(of, on);
  std::vector<lab> out;
  const auto add = [&]<class Space>(Space, double red, double green, double blue) {
    const auto seen = color::convert<color::oklab>(color::color<Space, double>{red, green, blue});
    out.push_back({seen[0], seen[1], seen[2]});
  };
  if (on == screen::rec2020) {
    std::vector<float> pixels(wide * high * 4);
    field.draw_wide(on, strength, 1, pixels, who);
    for (std::size_t at = 0; at < pixels.size(); at += 4)
      add(color::display_p3{}, static_cast<double>(pixels[at]), static_cast<double>(pixels[at + 1]),
          static_cast<double>(pixels[at + 2]));
    return out;
  }
  std::vector<std::uint8_t> pixels(wide * high * 4);
  field.draw(of, on, strength, 1, pixels, who);
  for (std::size_t at = 0; at < pixels.size(); at += 4) {
    const double red = pixels[at] / 255.0, green = pixels[at + 1] / 255.0,
                 blue = pixels[at + 2] / 255.0;
    on == screen::srgb ? add(color::srgb{}, red, green, blue)
                       : add(color::display_p3{}, red, green, blue);
  }
  return out;
}

// The largest differences from a column to the next along any row: a jump.
struct jumps {
  double blue = 0, elsewhere = 0, near_white = 0; // the last in the first eight rows
};
jumps largest(const std::vector<lab>& pixels) {
  jumps out;
  for (int y = 0; y < high; ++y)
    for (int x = 0; x < wide; ++x) {
      const double hue = color_field::hue_at((x + 0.5) / wide);
      double& most = hue > 235 && hue < 290 ? out.blue : y < 8 ? out.near_white : out.elsewhere;
      most = std::max(most, apart(pixels[y * wide + x], pixels[y * wide + (x + 1) % wide]));
    }
  return out;
}
} // namespace

// A column is 1.4 px of the page at its widest. The limit of sRGB has a step of 0.056 beside pure
// blue, which a person saw as an edge, and that of P3 one of 0.033. Beside yellow, in a row or
// two, a limit falls fast, too; there the field is as bright as the screen, and nobody has seen
// an edge.
//
// The colors of Rec. 2020 are stronger by up to a quarter than those of P3, and so are its
// differences; no field of it has been seen on a screen that shows it.
TEST_CASE("field: no row jumps in the blues, or anywhere, on any screen") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (const double strength : {1.0, 0.75, 0.5, 0.25}) {
      const jumps found = largest(drawn(*field, on, strength));
      const bool widest = on == screen::rec2020;
      CHECK(found.blue < (on == screen::p3 ? 0.019 : 0.0155));
      CHECK(found.elsewhere < (widest ? 0.0255 : 0.022));
      CHECK(found.near_white < (widest ? 0.0525 : 0.045));
    }
  // A field of more colors than the screen has: at its edge it is the screen's own.
  for (const auto& [of, on] : wider_fields) {
    const jumps found = largest(drawn(*field, on, 1, theme::vision::normal, of));
    CHECK(found.blue < (on == screen::srgb ? 0.0155 : 0.019));
    CHECK(found.elsewhere < 0.022);
    CHECK(found.near_white < 0.045);
  }
}

// How sharply the colors turn along a row, from four columns before to four after, where the
// field itself turns little: from yellow to blue. A clip of what the simulation puts beyond the
// screen turns by 0.039 to 0.054 there, which is seen as an edge.
TEST_CASE("field: no edge appears in it through the eyes of a color-blind person") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (const auto who : {theme::vision::protan, theme::vision::deutan, theme::vision::tritan}) {
      const std::vector<lab> pixels = drawn(*field, on, 1, who);
      const jumps found = largest(pixels);
      const bool widest = on == screen::rec2020;
      // Blue to red within 40 degrees, for one who sees no blue.
      CHECK(found.blue < (widest ? 0.0165 : 0.013));
      CHECK(found.elsewhere < 0.022);
      double sharpest = 0;
      for (int y = 8; y < high; ++y)
        for (int x = wide / 4; x < wide * 3 / 4; ++x) {
          const lab &before = pixels[y * wide + x - 4], &at = pixels[y * wide + x],
                    &after = pixels[y * wide + x + 4];
          sharpest = std::max(sharpest, std::hypot(before[0] - 2 * at[0] + after[0],
                                                   before[1] - 2 * at[1] + after[1],
                                                   before[2] - 2 * at[2] + after[2]));
        }
      CHECK(sharpest < (widest ? 0.046 : 0.036));
    }
}

TEST_CASE("view: grays stay, colors that the screen has nearly do, and none gets brighter") {
  const auto light = [](theme::hex of) { return color::luminance(of.as<color::srgb>()); };
  for (const auto who : {theme::vision::protan, theme::vision::deutan, theme::vision::tritan}) {
    double most = 0;
    for (std::uint32_t code = 0; code < 0x1000000; code += 4099) {
      const theme::hex value(code);
      const theme::hex seen = color::encode<color::b8g8r8x8>(
          studio::seen_on<color::srgb>(value.as<color::srgb>(), who));
      const auto exact =
          color::simulate(color::convert<color::srgb::parent>(value.as<color::srgb>()), who);
      most = std::max(most, std::abs(light(seen) - color::luminance(exact)));
    }
    CHECK(most < 0.01);
    for (const std::uint32_t gray : {0x000000u, 0x404040u, 0x808080u, 0xffffffu}) {
      const theme::hex seen = color::encode<color::b8g8r8x8>(
          studio::seen_on<color::srgb>(theme::hex(gray).as<color::srgb>(), who));
      CHECK(std::abs(static_cast<int>(seen.code & 255) - static_cast<int>(gray & 255)) <= 1);
    }
  }
}

TEST_CASE("field: each hue is as strong as the screen has it, but beside blue and at green") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (int hue = 0; hue < 360; ++hue) {
      double strongest = 0, most = 0;
      for (int y = 0; y < high; ++y) {
        const double lightness = color_field::lightness_at((y + 0.5) / high);
        const double limit = color_field::limit(on, lightness, hue);
        const double edge = field->edge(on, lightness, hue);
        CHECK(edge <= limit + 1e-9);
        strongest = std::max(strongest, edge);
        most = std::max(most, limit);
      }
      const bool widest = on == screen::rec2020;
      const bool blue = widest ? hue >= 245 && hue <= 248 : hue >= 260 && hue <= 272;
      const bool green = hue >= 136 && hue <= 148;
      const double at_blue = on == screen::srgb ? 0.79 : widest ? 0.87 : 0.93;
      CHECK(strongest > (blue ? at_blue : green ? 0.92 : 0.945) * most);
    }
}

TEST_CASE("field: the brightest colors of sRGB are in it at their place, to the bit") {
  const auto field = std::make_unique<color_field>();
  for (const std::uint32_t code :
       {0xffff00u, 0xff00ffu, 0x00ffffu, 0xff0000u, 0xff0080u, 0x8000ffu}) {
    const theme::tone tone = theme::tone_of(theme::hex(code));
    CHECK_EQ(color_field::nearest(field->color_at(screen::srgb, {tone[2], tone[0], 1})).code, code);
  }
}

TEST_CASE("field: every degree of the hue is as wide as another, and a place gives its hue back") {
  for (int hue = 0; hue < 360; ++hue) {
    const double x = color_field::place_of(hue);
    CHECK(std::abs(color_field::place_of(hue + 1) - x - 1 / 360.0) < 1e-12);
    CHECK(std::abs(color_field::hue_at(x) - hue) < 1e-9);
  }
  CHECK_EQ(color_field::place_of(0), 0.0);
  CHECK_EQ(color_field::place_of(360), 1.0);
}

TEST_CASE("field: the spot of a color gives the color back, to the bit") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut) {
    int others = 0;
    const auto look = [&](std::uint32_t code) {
      const auto spot = field->spot_of(on, theme::tone_of(theme::hex(code)));
      others += color_field::nearest(field->color_at(on, spot)).code != code;
    };
    for (const std::uint32_t code :
         {0x0000ffu, 0x0000feu, 0x0100ffu, 0x0001ffu, 0xff0000u, 0x00ff00u, 0xffff00u, 0x00ffffu,
          0xff00ffu, 0x000000u, 0xffffffu, 0x808080u, 0x010101u, 0xfefeffu})
      look(code);
    for (std::uint32_t code = 0; code < 0x1000000; code += 4099)
      look(code);
    CHECK_EQ(others, 0);
  }
}

// The steps are those of the page's sliders: 0.01 of a percent of the field's width for the hue,
// and 0.1 of a percent for the others.
TEST_CASE("field: the sliders reach pure blue and what is beside it") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (const std::uint32_t code : {0x0000ffu, 0x0000fau, 0x0505ffu}) {
      const theme::tone wanted = theme::tone_of(theme::hex(code));
      const double along = std::round(color_field::place_of(wanted[2]) * 10000) / 10000;
      const double hue = color_field::hue_at(along);
      const double lightness = std::round(wanted[0] * 1000) / 1000;
      const double handle =
          color_field::along(field->spot_of(on, {lightness, wanted[1], hue}).strength);
      const double strength = color_field::strength_at(std::round(handle * 1000) / 1000);
      const theme::hex found =
          color_field::nearest(field->color_at(on, {hue, lightness, strength}));
      const auto lab_of = [](theme::hex value) {
        const auto seen = color::convert<color::oklab>(theme::tone_of(value));
        return lab{seen[0], seen[1], seen[2]};
      };
      CHECK(apart(lab_of(found), lab_of(theme::hex(code))) < 0.006);
    }
}

TEST_CASE("field: the strength slider has the field, and in its last part the way to the limit") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (int hue = 0; hue < 360; hue += 6)
      for (const double lightness : {0.3, 0.45, 0.6, 0.85}) {
        double before = -1;
        for (int i = 0; i <= 100; ++i) {
          const double strength = color_field::strength_at(i / 100.0);
          CHECK(std::abs(color_field::along(strength) - i / 100.0) < 1e-12);
          const theme::tone at = field->color_at(on, {hue * 1.0, lightness, strength});
          CHECK(at[1] >= before);
          before = at[1];
          if (i == 90)
            CHECK(std::abs(at[1] - field->edge(on, lightness, hue)) < 1e-9);
        }
        CHECK(std::abs(before - color_field::limit(on, lightness, hue)) < 1e-9);
        // The strongest color of a screen is at the end, where the field has all of it too.
        CHECK_EQ(field->spot_of(on, {lightness, before, hue * 1.0}).strength, 2.0);
      }
}

TEST_CASE("field: no slider goes beyond the colors of the range, near black either") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut) {
    int beyond = 0;
    for (const double lightness : {0.0, 0.001, 0.004, 0.02, 0.1, 0.5, 0.9, 0.99, 0.999, 1.0})
      for (int hue = 0; hue < 360; hue += 9)
        for (const double strength : {0.7, 1.0, 2.0})
          beyond += !color_field::shows(on, field->color_at(on, {hue * 1.0, lightness, strength}));
    CHECK_EQ(beyond, 0);
  }
}

TEST_CASE("field: a picked color is one of the range, as near as no eye sees, a hex in sRGB") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut)
    for (const bool finer : {false, true}) {
      int beyond = 0, elsewhere = 0, hexes = 0, past_srgb = 0;
      for (const double lightness : {0.0, 0.004, 0.1, 0.45, 0.7, 0.9, 0.99, 1.0})
        for (int hue = 0; hue < 360; hue += 6)
          for (const double strength : {0.0, 0.5, 1.0, 1.9, 2.0}) {
            const studio::spot at{hue * 1.0, lightness, strength};
            const theme::given_color got = field->picked(on, at, finer);
            const theme::tone wanted = field->color_at(on, at);
            beyond += got.widest > on;
            // A hex can lie half of a step of 8 bits away, which near black is more.
            const double most = got.fine ? 0.003 : lightness < 0.11 ? 0.05 : 0.006;
            const theme::tone held = got.fine ? got.exact.exact() : theme::tone_of(got.value);
            elsewhere += color::delta_e_ok(color::convert<color::oklab>(wanted),
                                           color::convert<color::oklab>(held)) > most;
            hexes += !got.fine;
            past_srgb += got.widest > screen::srgb;
          }
      CHECK_EQ(beyond, 0);
      CHECK_EQ(elsewhere, 0);
      CHECK(finer ? hexes == 0 : hexes > 0);
      CHECK_EQ(past_srgb > 0, on != screen::srgb);
    }
}

TEST_CASE("field: the knob lies on a color like its own wherever the field has it") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : every_gamut) {
    const std::vector<lab> pixels = drawn(*field, on, 0.7);
    double most = 0;
    for (int y = 1; y < high; y += 7)
      for (int x = 1; x < wide; x += 7) {
        const auto at = field->color_at(on, {color_field::hue_at((x + 0.5) / wide),
                                             color_field::lightness_at((y + 0.5) / high), 0.7});
        const auto knob = color::convert<color::oklab>(at);
        most = std::max(most, apart(pixels[y * wide + x], {knob[0], knob[1], knob[2]}));
      }
    CHECK(most < 0.01);
  }
}

TEST_CASE("field: the line where sRGB ends has sRGB on one side of it alone") {
  const auto field = std::make_unique<color_field>();
  int in = 0, out = 0;
  for (int y = 0; y < high; y += 3)
    for (int x = 0; x < wide; x += 3) {
      const double hue = color_field::hue_at((x + 0.5) / wide);
      const double lightness = color_field::lightness_at((y + 0.5) / high);
      const double chroma = field->color_at(screen::p3, {hue, lightness, 0.85})[1];
      const double limit = color_field::limit(screen::srgb, lightness, hue);
      const double inside = field->inside(screen::srgb, screen::p3, 0.85, x, y);
      const double wider = field->color_at(screen::rec2020, {hue, lightness, 0.85})[1];
      CHECK(std::abs(field->inside(screen::p3, screen::rec2020, 0.85, x, y) -
                     (color_field::limit(screen::p3, lightness, hue) - wider)) < 0.003);
      CHECK(std::abs(inside - (limit - chroma)) < 0.003);
      ++(inside < 0 ? out : in);
      CHECK(field->inside(screen::srgb, screen::p3, 0.5, x, y) > 0);
    }
  CHECK(in > 100);
  CHECK(out > 100);
}

// The colors beyond sRGB of `line`, in cells.
int beyond(const studio::outline& line) {
  int out = 0;
  for (const auto& row : line.inside)
    for (const float each : row)
      out += each < 0;
  return out;
}

TEST_CASE("outline: an island of four cells has no line, one of five has, on either side") {
  for (const float sign : {1.0f, -1.0f}) {
    const auto line = std::make_unique<studio::outline>();
    for (auto& row : line->inside)
      for (float& each : row)
        each = sign;
    // Across the seam of the hues, so that it is one island and not two.
    for (const int x : {148, 149, 0, 1})
      line->inside[20][x] = -sign;
    CHECK(!line->path().view().empty());
    line->drop_scraps();
    CHECK(line->path().view().empty());
    for (const int x : {148, 149, 0, 1, 2})
      line->inside[20][x] = -sign;
    line->drop_scraps();
    CHECK(!line->path().view().empty());
    CHECK_EQ(beyond(*line), sign > 0 ? 5 : line->rows * line->columns - 5);
  }
}

TEST_CASE("outline: the line of a field stands between sRGB and what is beyond") {
  const auto field = std::make_unique<color_field>();
  const auto line = std::make_unique<studio::outline>();
  line->read(*field, screen::srgb, screen::p3, 0.9);
  const int all = beyond(*line);
  line->drop_scraps();
  CHECK(std::abs(beyond(*line) - all) < 20); // scraps alone
  const std::string path(line->path().view());
  CHECK(path.size() < 30000); // it has room for all of it
  double x = 0, y = 0;
  int points = 0;
  for (const char* at = path.c_str(); *at != 0;) {
    int read = 0;
    REQUIRE(std::sscanf(at + 1, "%lf %lf%n", &x, &y, &read) == 2);
    at += 1 + read;
    ++points;
    CHECK(x >= 0 && x <= wide && y >= 0 && y <= high);
  }
  CHECK(points > 100);
  CHECK_EQ(points % 2, 0);
}

TEST_CASE("field: while the strength moves it draws one sample of each step") {
  const auto field = std::make_unique<color_field>();
  std::vector<std::uint8_t> all(wide * high * 4), few(wide / 3 * (high / 3) * 4);
  field->draw(screen::srgb, screen::srgb, 0.8, 1, all);
  field->draw(screen::srgb, screen::srgb, 0.8, 3, few);
  int others = 0;
  for (int y = 0; y < high / 3; ++y)
    for (int x = 0; x < wide / 3 * 4; ++x)
      others +=
          few[y * (wide / 3) * 4 + x] != all[(y * 3 + 1) * wide * 4 + (x / 4 * 3 + 1) * 4 + x % 4];
  CHECK_EQ(others, 0);
}

TEST_CASE("field: a drawing at a step works out its own rows and no others, the same as of all") {
  const auto whole = std::make_unique<color_field>(), field = std::make_unique<color_field>();
  std::vector<std::uint8_t> all(wide * high * 4), few(wide / 6 * (high / 6) * 4), again = few;
  whole->draw(screen::p3, screen::srgb, 1, 1, all);
  CHECK_EQ(whole->missing(screen::p3) + whole->missing(screen::srgb), 0);
  CHECK_EQ(whole->missing(screen::rec2020), high);
  whole->draw(screen::p3, screen::srgb, 1, 6, again);
  field->draw(screen::p3, screen::srgb, 1, 6, few);
  CHECK(few == again);
  CHECK_EQ(field->missing(screen::p3), high - high / 6);
  CHECK_EQ(field->missing(screen::srgb), high - high / 6);
}

TEST_CASE("field: a color takes two rows of the field, and the same whatever else is there") {
  const auto whole = std::make_unique<color_field>();
  std::vector<std::uint8_t> all(wide * high * 4);
  whole->draw(screen::srgb, screen::srgb, 1, 1, all);
  for (const double lightness : {0.02, 0.45, 0.452, 0.8, 0.99}) {
    const auto field = std::make_unique<color_field>();
    CHECK_EQ(field->edge(screen::srgb, lightness, 264), whole->edge(screen::srgb, lightness, 264));
    CHECK_EQ(field->missing(screen::srgb), high - 2);
  }
}

TEST_CASE("field: ahead of its use it is worked out a row at a time, until none is missing") {
  const auto field = std::make_unique<color_field>();
  for (int left = high; left > 0; --left) {
    CHECK_EQ(field->missing(screen::rec2020), left);
    CHECK_EQ(field->work_ahead(screen::rec2020), left - 1);
  }
  CHECK_EQ(field->work_ahead(screen::rec2020), 0);
  CHECK_EQ(field->missing(screen::p3), high);
}

TEST_CASE("field: what the screen does not have is as strong as the screen's own field") {
  const auto field = std::make_unique<color_field>();
  constexpr double strength = 0.9;
  for (const auto& [of, on] : wider_fields) {
    const std::vector<lab> own = drawn(*field, on, 1),
                           shown = drawn(*field, on, strength, theme::vision::normal, of);
    int beyond = 0, inside = 0;
    double most = 0;
    for (int y = 0; y < high; y += 3)
      for (int x = 0; x < wide; x += 3) {
        const double hue = color_field::hue_at((x + 0.5) / wide);
        const double lightness = color_field::lightness_at((y + 0.5) / high);
        const auto wanted =
            color::convert<color::oklab>(field->color_at(of, {hue, lightness, strength}));
        const std::size_t at = static_cast<std::size_t>(y * wide + x);
        const bool more = field->inside(on, of, strength, x, y) < 0;
        ++(more ? beyond : inside);
        most =
            std::max(most, apart(shown[at], more ? own[at] : lab{wanted[0], wanted[1], wanted[2]}));
      }
    CHECK(beyond > 100);
    CHECK(inside > 100);
    // Beside pure blue and at green the own field stays a little inside the limit.
    CHECK(most < 0.05);
  }
}
