// The one buffer through which the page and the module's exports pass text (page.cpp,
// page_field.cpp).
#pragma once

#include <cstddef>

#include <vtr/theme/finding.hpp>
#include <vtr/wasm/module.hpp>

extern vtr::wasm::text_buffer<65536> shared; // defined in page.cpp

using page_text = vtr::theme::bounded_text<32768>;

template <std::size_t Most>
unsigned answer(const vtr::theme::bounded_text<Most>& text) noexcept {
  return shared.answer(text.view());
}
