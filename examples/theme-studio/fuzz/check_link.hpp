// What the fuzzer checks of a link (link_fuzz.cpp), and a test of it uses.
#pragma once

#include <string_view>

#include "../studio/color_text.hpp"
#include "../studio/link.hpp"

// The same of a text that the color box takes: what it reads it can write for a style sheet, an
// address and a program, each reads back as the same color, and every screen has it or a wider
// one does.
inline std::string_view check_color(std::string_view text) {
  for (const auto curve : {studio::rec2020_curve::camera, studio::rec2020_curve::gamma24}) {
    const auto first = studio::read_color(text, curve);
    if (!first)
      continue;
    if (first->widest == vtr::theme::gamut::none)
      return "a color that no screen has";
    const auto written = first->css();
    const auto same = [&](const auto& again) {
      return again && again->css().view() == written.view() && again->value == first->value &&
             again->widest == first->widest;
    };
    if (!same(studio::read_color(written.view())))
      return "the color of a style sheet is another";
    if (!same(studio::read_color(studio::as_code(*first).view())))
      return "the color of a program is another";
    if (!same(studio::from_address(studio::as_address(*first).view())))
      return "the color of an address is another";
  }
  return {};
}

// Empty, or what is wrong: a text that is taken reads back as the same design once it is
// written, and the writing does not change again.
inline std::string_view check_link(std::string_view text) {
  const auto first = studio::read_link(text);
  if (!first)
    return {};
  const std::uint32_t made = first->made == 0 ? 1 : first->made;
  const studio::link_text link = studio::write_link(first->what, made);
  if (link.view().size() == sizeof link.text)
    return "the link is cut off";
  const auto again = studio::read_link(link.view());
  if (!again)
    return "its own link is refused";
  if (again->made != made)
    return "the fingerprint changed";
  return studio::write_link(again->what, made).view() == link.view() ? std::string_view{}
                                                                     : "the design changed";
}
