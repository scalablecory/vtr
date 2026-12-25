// Checks a theme with an override that is hard to read, and repairs it, as an editor would.
#include <cstdio>
#include <vtr/theme/repair.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

int main() {
  // guide: repair
  auto look = theme::from(0x6d28d9).with(theme::light, text_soft, 0x9a9a9a);
  for (const auto& each : theme::check(look, theme::derive(look, theme::light))) {
    const auto words = theme::describe(each);
    std::printf("%.*s\n", static_cast<int>(words.size()), words.data());
  }

  if (const auto better = theme::repair(look, theme::light, text_soft)) {
    const auto color = better->value.css();
    std::printf("use %.*s? it is %.2f away\n", static_cast<int>(color.size()), color.data(),
                better->moved);
    look = look.instead(theme::light, text_soft, better->value);
  }
  // guide: end
  const bool ok = theme::check(look, theme::derive(look, theme::light)).ok();
  std::puts(ok ? "nothing is wrong now" : "still wrong");
}
