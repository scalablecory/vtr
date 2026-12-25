// What the exports of page.cpp and page_field.cpp share: the one buffer through which the page
// and the module pass text, the color that a person has in hand, and the screen and the eyes that
// the page is shown on and through.
#pragma once

#include <cstddef>
#include <string_view>

#include <vtr/theme/finding.hpp>
#include <vtr/theme/given.hpp>
#include <vtr/wasm/module.hpp>

#include "color_text.hpp"
#include "screens.hpp"

extern vtr::wasm::text_buffer<65536> shared; // defined in page.cpp

// The color that read_color or pick took, which set_seed, set_second and give then use: the page
// itself holds no color but as a text.
extern vtr::theme::given_color in_hand; // defined in page.cpp

// Every color that goes to the page to be looked at is as the screen shows it and as these eyes
// see it; one that goes there to be read, or chosen, is the true one. What stands for one color is
// what the library measures its findings with, and only a gradient goes through view.hpp.
extern vtr::theme::vision eyes;     // defined in page.cpp, set by look_through
extern vtr::theme::gamut screen_on; // defined in page_field.cpp, set by show_on

inline auto shown_here(const vtr::theme::given_color& value) noexcept {
  return studio::as_shown(studio::exactly(value), screen_on, eyes);
}

using page_text = vtr::theme::bounded_text<32768>;

template <std::size_t Most>
unsigned answer(const vtr::theme::bounded_text<Most>& text) noexcept {
  return shared.answer(text.view());
}
