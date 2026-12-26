// web's matcher (libraries/net/web, detail/match.hpp) in an image, whose searches for a
// segment's end and a '%' differ from a hosted program's, on 32-bit targets too: the cases
// of its hosted test, web_match_test, each path beside bytes that would change the answer
// if they were read.
#include <cstddef>
#include <string_view>
#include <vtr/platform/platform.hpp>
#include <vtr/web/testing/match_cases.hpp>

int vtr::platform::app_main() noexcept {
  using vtr::platform::print;
  namespace cases = vtr::web::testing;
  constexpr std::size_t room = 256, guard = 16;
  static char buffer[room + 2 * guard];
  int failed = 0;
  for (const cases::match_case& c : cases::cases) {
    if (c.path.size() > room) {
      print("web match: no room for a path\n");
      return 1;
    }
    for (const char around : {'/', '%', 'e'}) {
      for (char& byte : buffer)
        byte = around;
      for (std::size_t i = 0; i < c.path.size(); ++i)
        buffer[guard + i] = c.path[i];
      const std::string_view path(buffer + guard, c.path.size());
      if (!agrees(c, cases::match<cases::api>(c.method, path), path)) {
        buffer[guard + c.path.size()] = '\0';
        print("web match: %s beside '%c'\n", buffer + guard, around);
        ++failed;
      }
    }
  }
  print("web match %s\n", failed == 0 ? "ok" : "FAILED");
  return failed == 0 ? 0 : 1;
}
