// What the page calls to draw its field of colors, the knob and the sliders (field.hpp). A color
// on its way to the screen is a text as CSS has it, in sRGB or in the numbers of Display P3; the
// page adds none.
#include <cstdint>

#include <vtr/wasm/module.hpp>

#include "field.hpp"
#include "outline.hpp"
#include "page_text.hpp"

namespace theme = vtr::theme;
using studio::color_field;
using studio::screen;

constinit theme::gamut screen_on = theme::gamut::srgb;

namespace {
constinit color_field field;
constexpr int samples = color_field::wide * color_field::high * 4;
constinit std::uint8_t pixels[samples]{};
constinit float wide_pixels[samples]{};
constinit screen range = screen::srgb; // the colors that the field and the sliders go over

double in_field(double strength) noexcept { return strength < 1 ? strength : 1; }
screen gamut_of(int which) noexcept {
  return which <= 0 ? screen::srgb : which == 1 ? screen::p3 : screen::rec2020;
}
} // namespace

// What the screen has: 0 sRGB, 1 Display P3, 2 Rec. 2020. Every color below is for it.
VTR_WASM_EXPORT(show_on) void show_on(int which) { screen_on = gamut_of(which); }
// The colors to choose from, counted likewise: more than the screen has, or fewer.
VTR_WASM_EXPORT(range_over) void range_over(int which) { range = gamut_of(which); }

VTR_WASM_EXPORT(field_width) int field_width() { return color_field::wide; }
VTR_WASM_EXPORT(field_height) int field_height() { return color_field::high; }
// Whether draw_field_wide has to draw it, for a canvas of finer numbers.
VTR_WASM_EXPORT(field_is_wide) int field_is_wide() {
  return screen_on == screen::rec2020 && range == screen::rec2020;
}
// The field's pixels, in sRGB, or on another screen in Display P3: each one, or of each `step` in
// a row and of each `step` rows one, while the strength moves. A strength beyond the field's edge
// draws the edge.
VTR_WASM_EXPORT(draw_field) const std::uint8_t* draw_field(double strength, int step) {
  field.draw(range, screen_on == screen::srgb ? screen::srgb : screen::p3, in_field(strength), step,
             pixels, eyes);
  return pixels;
}
VTR_WASM_EXPORT(draw_field_wide) const float* draw_field_wide(double strength, int step) {
  field.draw_wide(range, in_field(strength), step, wide_pixels, eyes);
  return wide_pixels;
}

// The rows that are not worked out yet, for the field, its lines and its words: with none
// missing each of them is quick. Until then the page draws the field at a step, and none of the
// others.
VTR_WASM_EXPORT(field_missing) int field_missing() {
  int out = 0;
  for (int which = 0; gamut_of(which) < range; ++which)
    out += field.missing(gamut_of(which));
  return out + field.missing(range);
}
// Works out one row, first of what is missing now, then of what another range will need, and gives
// how many are missing in all.
VTR_WASM_EXPORT(field_ahead) int field_ahead() {
  constexpr screen every[] = {screen::srgb, screen::p3, screen::rec2020};
  int out = 0;
  bool worked = false;
  const auto look = [&](screen on) {
    const int left = field.missing(on);
    out += left != 0 && !worked ? field.work_ahead(on) : left;
    worked = worked || left != 0;
  };
  look(range);
  for (const screen each : every)
    if (each != range)
      look(each);
  return out;
}

// Between a place of the field, in parts of its width and height, and a hue and a lightness.
VTR_WASM_EXPORT(hue_at) double hue_at(double x) { return color_field::hue_at(x); }
VTR_WASM_EXPORT(place_of) double place_of(double hue) { return color_field::place_of(hue); }
VTR_WASM_EXPORT(lightness_at) double lightness_at(double y) { return color_field::lightness_at(y); }
VTR_WASM_EXPORT(height_of) double height_of(double lightness) {
  const double y = (color_field::top - lightness) / (color_field::top - color_field::bottom);
  return y < 0 ? 0 : y > 1 ? 1 : y;
}

// The spot of the color that the text names: 0 its hue, 1 its lightness, 2 its strength.
VTR_WASM_EXPORT(spot_of) double spot_of(unsigned length, int which) {
  const auto value = studio::read_color(shared.received(length));
  if (!value)
    return 0;
  const studio::spot at = field.spot_of(range, studio::exactly(*value));
  return which == 0 ? at.hue : which == 1 ? at.lightness : at.strength;
}
// Takes the color at a spot in hand, as color_field::picked has it.
VTR_WASM_EXPORT(pick) void pick(double hue, double lightness, double strength, int finer) {
  in_hand = field.picked(range, {hue, lightness, strength}, finer != 0);
}

// Between a strength and its place on the slider, 0 to 1: the same for every color, so that the
// slider's handle stays while the hue or the lightness moves.
VTR_WASM_EXPORT(along) double along(double strength) { return color_field::along(strength); }
VTR_WASM_EXPORT(strength_at) double strength_at(double x) { return color_field::strength_at(x); }
// The place on it where a gamut, 0 sRGB or 1 P3, ends; 1 where the slider goes over no more.
VTR_WASM_EXPORT(gamut_end) double gamut_end(int which, double hue, double lightness) {
  if (gamut_of(which) >= range)
    return 1;
  const double most = color_field::limit(gamut_of(which), lightness, hue);
  if (most >= 0.995 * color_field::limit(range, lightness, hue))
    return 1;
  return along(field.spot_of(range, {lightness, most, hue}).strength);
}

// The colors along a slider, for a gradient: 0 the hue, 1 the lightness, 2 the strength. The
// first two are of the field, which has no edges, and the hues stand where it has them; the last
// goes to the limit.
VTR_WASM_EXPORT(track)
unsigned track(unsigned, int which, double hue, double lightness, double strength) {
  constexpr int stops[] = {36, 10, 10}; // one of the last ten is where the field ends
  page_text out;
  const int count = stops[which < 0 || which > 2 ? 2 : which];
  for (int i = 0; i <= count; ++i) {
    const double t = static_cast<double>(i) / count;
    const studio::spot at =
        which == 0   ? studio::spot{color_field::hue_at(t), lightness, in_field(strength)}
        : which == 1 ? studio::spot{hue, t, in_field(strength)}
                     : studio::spot{hue, lightness, strength_at(t)};
    out.add(i == 0 ? "" : ",");
    out.add(studio::as_shown(field.color_at(range, at), screen_on, eyes, studio::shown_as::gradient)
                .view());
  }
  return answer(out);
}

// The line where a gamut, 0 sRGB or 1 P3, ends in the field at a strength, as an SVG path in the
// field's pixels; nothing when all of the field is inside.
VTR_WASM_EXPORT(gamut_line) unsigned gamut_line(unsigned, int which, double strength) {
  if (gamut_of(which) >= range)
    return answer(page_text());
  static constinit studio::outline line;
  line.read(field, gamut_of(which), range, in_field(strength));
  // None when nothing is beyond by what an eye could see.
  float least = 0;
  for (const auto& row : line.inside)
    for (const float each : row)
      least = each < least ? each : least;
  if (least > -0.002f)
    return answer(page_text());
  line.drop_scraps();
  return answer(line.path());
}

// Where a word fits that says what is beyond that line: the place farthest outside, 0 its x and 1
// its y, in parts of the field, or -1 when there is none. It stays away from the hue and the
// lightness of the knob, and the word for sRGB from what is beyond P3.
VTR_WASM_EXPORT(beyond_at)
double beyond_at(int which, int axis, double strength, double hue, double lightness) {
  const screen inner = gamut_of(which);
  if (inner >= range)
    return -1;
  constexpr int wide = color_field::wide, high = color_field::high;
  constexpr int half = 34, room = 16; // of the word, and of the text at the bottom
  const bool has_next = inner == screen::srgb && range == screen::rec2020;
  const double knob_x = place_of(hue) * wide, knob_y = height_of(lightness) * high;
  double most = 0.002; // as gamut_line
  int at[2] = {-1, -1};
  for (int y = 12; y < high - room - 8; y += 4)
    for (int x = half; x < wide - half; x += 4) {
      const double from_knob = x < knob_x ? knob_x - x : x - knob_x;
      if (from_knob < half + 16 && y > knob_y - 22 && y < knob_y + 22)
        continue;
      double beyond = -field.inside(inner, range, in_field(strength), x, y);
      if (has_next) { // as far from the one line as from the other
        const double inside = field.inside(screen::p3, range, in_field(strength), x, y);
        beyond = inside < beyond ? inside : beyond;
      }
      if (beyond > most) {
        most = beyond;
        at[0] = x;
        at[1] = y;
      }
    }
  return at[0] < 0 ? -1 : axis == 0 ? (at[0] + 0.5) / wide : (at[1] + 0.5) / high;
}
