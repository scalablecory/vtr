// Lets a person choose the color of the program while it runs: reads what they typed, makes
// the dark theme and says what is worth knowing about it.
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/color/hex.hpp>
#include <vtr/theme/check.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// guide: choose
// The dark theme for a color that somebody typed, or nothing when it is no color.
std::optional<theme::palette> choose(std::string_view typed) {
  const auto code = vtr::color::parse_hex_code(typed);
  if (!code)
    return std::nullopt;
  const auto look = theme::from(theme::hex(*code));
  const auto colors = theme::derive(look, theme::dark);
  for (const auto& each : theme::remarks(look, colors)) {
    const auto words = theme::describe(each);
    std::printf("  %.*s\n", static_cast<int>(words.size()), words.data());
  }
  return colors;
}
// guide: end

int main() {
  for (const char* const typed : {"#1E88E5", "2b1700", "#e11d2e", "plum"}) {
    std::printf("%s\n", typed);
    if (const auto colors = choose(typed)) {
      const auto fill = *colors->find(accent), words = *colors->find(on_accent);
      std::printf("  button %s, its text %s\n", fill.css().c_str(), words.css().c_str());
    } else {
      std::puts("  not a color: write it as #1f78b5");
    }
  }
}
