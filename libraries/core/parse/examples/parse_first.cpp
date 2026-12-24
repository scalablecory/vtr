// A program's colored output, without the colors. It came in three pieces, and both codes
// are cut in two.
#include "uncolor.hpp"
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/parse/seam.hpp>

int main() {
  constexpr std::string_view first = "test 1 \x1b[3", second = "2mpassed\x1b", third = "[0m\n";
  const std::span<const char> pieces[] = {first, second, third};

  uncolor kernel;
  auto print = [](std::span<const char> text) { std::fwrite(text.data(), 1, text.size(), stdout); };
  vtr::parse::position at;
  vtr::parse::run_segments(kernel, pieces, print, at);
}
