// This week's passwords for a café's guests: the secret comes from Linux, once, and a
// generator picks every letter with it.
#include <cstdio>
#include <string_view>
#include <vtr/random/generator.hpp>
#include <vtr/random/getrandom.hpp>

int main() {
  vtr::random::getrandom_source linux_source;
  vtr::random::generator luck(vtr::random::key{0, 0}); // the same for everybody, until seeded
  if (!vtr::random::seed_from(linux_source, luck)) {
    std::puts("Linux gives no random numbers, so there is no Wi-Fi today");
    return 1;
  }
  constexpr std::string_view letters = "abcdefghjkmnpqrstuvwxyz23456789"; // no l, i, o, 0, 1
  for (const char* day : {"Friday", "Saturday", "Sunday"}) {
    std::printf("%-9s ", day);
    for (int i = 0; i < 12; ++i)
      std::putchar(letters[luck.below(static_cast<std::uint32_t>(letters.size()))]);
    std::puts("");
  }
}
