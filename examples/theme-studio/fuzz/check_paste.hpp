// What the fuzzer checks of a pasted text (paste_fuzz.cpp), and a test of it uses.
#pragma once

#include <algorithm>
#include <string_view>

#include "../studio/paste.hpp"
#include "../studio/snippet.hpp"
#include "check_link.hpp"

// Empty, or what is wrong. A text that is taken gives a design whose own snippet reads back as
// the same one, and that a link can hold; one that is refused has a line of that text, and a
// reason that can be shown whatever the text has.
inline std::string_view check_paste(std::string_view text) {
  const studio::pasted first = studio::read_snippet(text);
  if (first.why.length != 0) {
    const auto lines = 1 + std::ranges::count(text, '\n');
    if (first.line < 1 || first.line > lines)
      return "the line is not one of the text";
    if (first.why.view().size() == sizeof first.why.text)
      return "the reason is cut off";
    return std::ranges::all_of(first.why.view(), [](char c) { return c >= ' ' && c <= '~'; })
               ? std::string_view{}
               : "the reason has what the text brought";
  }
  const std::uint32_t made = first.read.made == 0 ? 1 : first.read.made;
  const studio::snippet_text own = studio::write_snippet(first.read.what, made, false);
  const studio::pasted again = studio::read_snippet(own.view());
  if (again.why.length != 0)
    return "its own snippet is refused";
  if (studio::write_snippet(again.read.what, made, false).view() != own.view())
    return "the design changed";
  if (first.read.what.pinned && again.read.made != made)
    return "the fingerprint changed";
  return check_link(studio::write_link(first.read.what, made).view());
}
