// What the exports of page.cpp and page_field.cpp share: the one buffer through which the page
// and the module pass text, and whose eyes the page is shown through.
#pragma once

#include <cstddef>

#include <vtr/theme/finding.hpp>
#include <vtr/wasm/module.hpp>

#include "view.hpp"

extern vtr::wasm::text_buffer<65536> shared; // defined in page.cpp

// Every color that goes to the page to be looked at is as they see it; a color that goes there to
// be read, or chosen, is the true one.
extern vtr::theme::vision eyes; // defined in page.cpp, set by look_through
inline vtr::theme::hex seen(vtr::theme::hex value) noexcept {
  if (eyes == vtr::theme::vision::normal)
    return value;
  return vtr::color::encode<vtr::color::b8g8r8x8>(
      studio::seen_on<vtr::color::srgb>(value.as<vtr::color::srgb>(), eyes));
}

using page_text = vtr::theme::bounded_text<32768>;

template <std::size_t Most>
unsigned answer(const vtr::theme::bounded_text<Most>& text) noexcept {
  return shared.answer(text.view());
}
