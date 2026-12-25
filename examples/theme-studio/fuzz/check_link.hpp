// What the fuzzer checks of a link (link_fuzz.cpp), and a test of it uses.
#pragma once

#include <string_view>

#include "../studio/link.hpp"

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
