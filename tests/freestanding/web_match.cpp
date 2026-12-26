// web's matcher (libraries/net/web, detail/match.hpp) in an image, whose searches for a
// segment's end and a '%' differ from a hosted program's, on 32-bit targets too: the cases
// of its hosted test, web_match_test, each path beside bytes that would change the answer
// if they were read.
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/platform/platform.hpp>
#include <vtr/web/testing/match_cases.hpp>

namespace {

namespace cases = vtr::web::testing;
using vtr::platform::print;

// How many of `all`, requests to `Table`, are answered wrongly.
template <class Table>
int failures(std::span<const cases::match_case> all) {
  constexpr std::size_t room = 256, guard = 16;
  static char buffer[room + 2 * guard];
  int failed = 0;
  for (const cases::match_case& c : all) {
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
      if (!agrees(c, cases::match<Table>(c.method, path), path)) {
        buffer[guard + c.path.size()] = '\0';
        print("web match: %s beside '%c'\n", buffer + guard, around);
        ++failed;
      }
    }
  }
  return failed;
}

} // namespace

int vtr::platform::app_main() noexcept {
  int failed =
      failures<cases::api>(cases::cases) + failures<cases::captures_only>(cases::capture_cases);
  if (!cases::escapes_change_nothing()) {
    print("web match: an escape changes the answer\n");
    ++failed;
  }
  print("web match %s\n", failed == 0 ? "ok" : "FAILED");
  return failed == 0 ? 0 : 1;
}
