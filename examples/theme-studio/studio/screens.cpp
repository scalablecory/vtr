#include "screens.hpp"

#include <vtr/color/format.hpp>
#include <vtr/color/gamut.hpp>
#include <vtr/color/vision.hpp>

#include "field.hpp"
#include "view.hpp"

namespace studio {

namespace {
template <class Color>
theme::given_color given(const theme::wide_palette& all, const Color& value, int at) noexcept {
  const theme::hex plain = all.srgb.value[at];
  return value == Color(plain) ? theme::given_color(plain) : theme::given_color(value);
}

// Where the screen has it, as that person sees it, in the numbers of Display P3: those below 0
// or above 1 are colors that only Rec. 2020 has.
template <class Space>
color::color<color::display_p3, double> seen_there(const theme::tone& wanted, theme::vision who,
                                                   shown_as what) noexcept {
  const auto here = color::gamut_map<Space>(wanted);
  if (what == shown_as::gradient)
    return color::convert<color::display_p3>(seen_on<Space>(here, who));
  const auto light = color::convert<typename Space::parent>(here);
  return color::convert<color::display_p3>(
      who == theme::vision::normal ? light : color::clip(color::simulate(light, who)));
}
} // namespace

std::optional<theme::given_color> color_on(const theme::wide_palette& colors, theme::gamut on,
                                           const theme::role& who) noexcept {
  const int at = colors.srgb.index(who);
  if (at < 0)
    return std::nullopt;
  if (on >= theme::gamut::rec2020 && colors.widest >= theme::gamut::rec2020)
    return given(colors, colors.rec2020.value[at], at);
  if (on >= theme::gamut::p3 && colors.widest >= theme::gamut::p3)
    return given(colors, colors.p3.value[at], at);
  return colors.srgb.value[at];
}

theme::bounded_text<64> as_shown(const theme::tone& wanted, theme::gamut on, theme::vision who,
                                 shown_as what) noexcept {
  theme::bounded_text<64> out;
  if (on == theme::gamut::srgb ||
      (who == theme::vision::normal && color_field::shows(theme::gamut::srgb, wanted))) {
    const theme::hex value = color_field::nearest(wanted);
    if (who == theme::vision::normal)
      return out.add(value.css());
    return out.add((what == shown_as::sample
                        ? theme::seen_by(value, who)
                        : theme::hex{color::encode<color::b8g8r8x8>(
                              seen_on<color::srgb>(value.as<color::srgb>(), who))})
                       .css());
  }
  const auto shown = on == theme::gamut::p3 ? seen_there<color::display_p3>(wanted, who, what)
                                            : seen_there<color::rec2020>(wanted, who, what);
  out.add("color(display-p3");
  for (const double part : shown.c) {
    // P3's own end at 0 and 1, where a conversion leaves them by a rounding.
    const double value = on == theme::gamut::p3 ? (part < 0 ? 0 : part > 1 ? 1 : part) : part;
    out.add(value < 0 ? " -" : " ").add_decimal(value < 0 ? -value : value, 4);
  }
  return out.add(")");
}

} // namespace studio
