// What the page calls to draw its field of colors, the knob and the sliders (field.hpp). A color
// on its way to the screen is a text as CSS has it, in sRGB or in Display P3; the page adds none.
#include <cstdint>

#include <vtr/color/hex.hpp>
#include <vtr/wasm/module.hpp>

#include "field.hpp"
#include "page_text.hpp"

namespace color = vtr::color;
namespace theme = vtr::theme;

namespace {
constinit studio::color_field field;
constinit std::uint8_t pixels[studio::color_field::wide * studio::color_field::high * 4]{};
studio::screen shown_on = studio::screen::srgb;

bool is_srgb(const theme::tone& wanted) noexcept {
  return studio::color_field::shows(studio::screen::srgb, wanted);
}
// The color as this screen shows it.
void add_color(page_text& out, const theme::tone& wanted) noexcept {
  if (shown_on == studio::screen::srgb || is_srgb(wanted)) {
    out.add(studio::color_field::nearest(wanted).css());
    return;
  }
  const auto shown = color::convert<color::display_p3>(wanted);
  out.add("color(display-p3");
  for (const double part : shown.c)
    out.add(" ").add_decimal(part < 0 ? 0 : part > 1 ? 1 : part, 4);
  out.add(")");
}
} // namespace

// The screen has Display P3, or not: from here on every color below is of that screen.
VTR_WASM_EXPORT(show_on) void show_on(int p3) {
  shown_on = p3 != 0 ? studio::screen::p3 : studio::screen::srgb;
}

VTR_WASM_EXPORT(field_width) int field_width() { return studio::color_field::wide; }
VTR_WASM_EXPORT(field_height) int field_height() { return studio::color_field::high; }
// The field's pixels, in the screen's space: each one, or of each `step` in a row and of each
// `step` rows one, while the strength moves. A strength beyond the field's edge draws the edge.
VTR_WASM_EXPORT(draw_field) const std::uint8_t* draw_field(double strength, int step) {
  field.draw(shown_on, strength < 1 ? strength : 1, step, pixels);
  return pixels;
}

// Between a place of the field, in parts of its width and height, and a hue and a lightness.
VTR_WASM_EXPORT(hue_at) double hue_at(double x) { return studio::color_field::hue_at(x); }
VTR_WASM_EXPORT(place_of) double place_of(double hue) { return studio::color_field::place_of(hue); }
VTR_WASM_EXPORT(lightness_at) double lightness_at(double y) {
  return studio::color_field::lightness_at(y);
}
VTR_WASM_EXPORT(height_of) double height_of(double lightness) {
  const double y = (studio::color_field::top - lightness) /
                   (studio::color_field::top - studio::color_field::bottom);
  return y < 0 ? 0 : y > 1 ? 1 : y;
}

// The spot of a color: 0 its hue, 1 its lightness, 2 its strength.
VTR_WASM_EXPORT(spot_of) double spot_of(unsigned code, int which) {
  const studio::spot at = field.spot_of(shown_on, theme::tone_of(theme::hex(code)));
  return which == 0 ? at.hue : which == 1 ? at.lightness : at.strength;
}
// The sRGB color at a spot, the nearest when the spot is outside, and whether it is.
VTR_WASM_EXPORT(pick) unsigned pick(double hue, double lightness, double strength) {
  return studio::color_field::nearest(field.color_at(shown_on, {hue, lightness, strength})).code;
}
VTR_WASM_EXPORT(is_outside) int is_outside(double hue, double lightness, double strength) {
  return !is_srgb(field.color_at(shown_on, {hue, lightness, strength}));
}
// The color at a spot, for the knob.
VTR_WASM_EXPORT(paint) unsigned paint(unsigned, double hue, double lightness, double strength) {
  page_text out;
  add_color(out, field.color_at(shown_on, {hue, lightness, strength}));
  return answer(out);
}

// The strength slider goes to the screen's limit: its place, the strength at a place, and the
// place where sRGB ends, 1 on an sRGB screen.
VTR_WASM_EXPORT(part_of_limit) double part_of_limit(double hue, double lightness, double strength) {
  return field.part_of_limit(shown_on, {hue, lightness, strength});
}
VTR_WASM_EXPORT(pull) double pull(double hue, double lightness, double part) {
  return field.pull(shown_on, lightness, hue, part);
}
VTR_WASM_EXPORT(srgb_end) double srgb_end(double hue, double lightness) {
  const double most = studio::color_field::limit(shown_on, lightness, hue);
  return most <= 0 ? 1 : studio::color_field::limit(studio::screen::srgb, lightness, hue) / most;
}

// The colors along a slider, for a gradient: 0 the hue, 1 the lightness, 2 the strength. The
// first two are of the field, which has no edges; the last goes to the limit.
VTR_WASM_EXPORT(track)
unsigned track(unsigned, int which, double hue, double lightness, double strength) {
  constexpr int stops[] = {36, 10, 8};
  const double within = strength < 1 ? strength : 1;
  page_text out;
  const int count = stops[which < 0 || which > 2 ? 2 : which];
  for (int i = 0; i <= count; ++i) {
    const double t = static_cast<double>(i) / count;
    const studio::spot at =
        which == 0   ? studio::spot{360 * t, lightness, within}
        : which == 1 ? studio::spot{hue, t, within}
                     : studio::spot{hue, lightness, field.pull(shown_on, lightness, hue, t)};
    out.add(i == 0 ? "" : ",");
    add_color(out, field.color_at(shown_on, at));
  }
  return answer(out);
}

// Where a word fits that says what is beyond that line: the place farthest outside sRGB, 0 its
// x and 1 its y, in parts of the field, or -1 when there is none. It stays away from the hue and
// the lightness of the knob.
VTR_WASM_EXPORT(beyond_at)
double beyond_at(int which, double strength, double hue, double lightness) {
  if (shown_on == studio::screen::srgb)
    return -1;
  constexpr int wide = studio::color_field::wide, high = studio::color_field::high;
  constexpr int half = 34, room = 16; // of the word, and of the text at the bottom
  const double knob_x = place_of(hue) * wide, knob_y = height_of(lightness) * high;
  double most = 0.002; // as srgb_line
  int at[2] = {-1, -1};
  for (int y = 12; y < high - room - 8; y += 4)
    for (int x = half; x < wide - half; x += 4) {
      const double from_knob = x < knob_x ? knob_x - x : x - knob_x;
      if (from_knob < half + 16 && y > knob_y - 22 && y < knob_y + 22)
        continue;
      const double beyond = -field.inside_srgb(strength < 1 ? strength : 1, x, y);
      if (beyond > most) {
        most = beyond;
        at[0] = x;
        at[1] = y;
      }
    }
  return at[0] < 0 ? -1 : which == 0 ? (at[0] + 0.5) / wide : (at[1] + 0.5) / high;
}

// The line where sRGB ends in the field at a strength, as an SVG path in the field's pixels;
// nothing on an sRGB screen, or when all of the field is inside.
VTR_WASM_EXPORT(srgb_line) unsigned srgb_line(unsigned, double strength) {
  page_text out;
  if (shown_on == studio::screen::srgb)
    return answer(out);
  // Marching squares: in each square of samples, a line between the sides that it crosses.
  constexpr int step = 2, wide = studio::color_field::wide, high = studio::color_field::high;
  const double drawn = strength < 1 ? strength : 1;
  const auto add_point = [&](double x, double y) {
    out.add_decimal(x, 1).add(" ").add_decimal(y, 1);
  };
  // None around a scrap of a few pixels that differ by less than an eye sees.
  double least = 0;
  for (int y = 0; y < high; y += step)
    for (int x = 0; x < wide; x += step)
      if (const double inside = field.inside_srgb(drawn, x, y); inside < least)
        least = inside;
  if (least > -0.002)
    return answer(out);
  // To the borders of the field: the hues are a circle, and the last row stands for the border.
  for (int y = 0; y < high; y += step)
    for (int x = 0; x < wide; x += step) {
      const int corner[4][2] = {{x, y}, {x + step, y}, {x + step, y + step}, {x, y + step}};
      double inside[4];
      for (int i = 0; i < 4; ++i)
        inside[i] = field.inside_srgb(drawn, corner[i][0] % wide,
                                      corner[i][1] < high ? corner[i][1] : high - 1);
      int found = 0;
      for (int i = 0; i < 4; ++i) {
        const int next = (i + 1) % 4;
        if ((inside[i] < 0) == (inside[next] < 0))
          continue;
        const double part = inside[i] / (inside[i] - inside[next]);
        out.add(found++ % 2 == 0 ? "M" : "L");
        add_point(corner[i][0] + part * (corner[next][0] - corner[i][0]),
                  corner[i][1] + part * (corner[next][1] - corner[i][1]));
      }
    }
  return answer(out);
}
