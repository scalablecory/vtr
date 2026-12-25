// A color as text: what a person types or pastes, and what an address and a snippet hold.
//
//   6d28d9   #6d28d9   #62d   0x6d28d9        sRGB, as everywhere
//   p3 00c26e   rec2020 20c04a                the same six digits in a wider space
//   oklch(0.70165 0.22602 158.12)             as a style sheet has it, also with 70.165%
//   color(display-p3 0 0.76 0.43)             and with srgb or rec2020
//   theme::oklch(0.70165, 0.22602, 158.12)    as C++ has it, also theme::p3(0x00c26e)
//
// The text is a stranger's: whatever is none of these is no color.
#pragma once

#include <optional>
#include <string_view>

#include <vtr/theme/finding.hpp>
#include <vtr/theme/given.hpp>

namespace studio {

namespace theme = vtr::theme;

// How this browser decodes `color(rec2020 ...)`: by the function of a camera, which is also the
// library's, or by a gamma of 2.4, as later texts of CSS Color 4 have it.
enum class rec2020_curve { camera, gamma24 };

// Nothing for a text that is no color, and for a color that not even Rec. 2020 has.
[[nodiscard]] std::optional<theme::given_color>
read_color(std::string_view text, rec2020_curve curve = rec2020_curve::camera) noexcept;

// The color as an address has it, "6d28d9" or "oklch-0.70165-0.22602-158.12", and the way back,
// which takes exactly what the first writes.
[[nodiscard]] theme::bounded_text<32> as_address(const theme::given_color& value) noexcept;
[[nodiscard]] std::optional<theme::given_color> from_address(std::string_view text) noexcept;
// "0x6d28d9" or "theme::oklch(0.70165, 0.22602, 158.12)".
[[nodiscard]] theme::bounded_text<48> as_code(const theme::given_color& value) noexcept;

} // namespace studio
