// The style sheet of a theme in oklch(), with the colors as they were before they were rounded
// to 24 bits.
#include <cstdio>
#include <vtr/theme/unrounded.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
// guide: sheet
constexpr theme::unrounded<look> exact;
constexpr auto sheet = theme::css_sheet<exact, ground, surface, text, accent, on_accent>;
// guide: end

int main() { std::fwrite(sheet.data(), 1, sheet.size(), stdout); }
