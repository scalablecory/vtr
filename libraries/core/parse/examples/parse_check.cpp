// Cuts a text at every place into two pieces and into three, and compares what comes out
// with what the whole text gives: for the parser of uncolor.hpp, and for one that forgets
// between two pieces where it was.
#include "uncolor.hpp"
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/check_splits.hpp>

// guide: check
std::string without_colors(vtr::parse::testing::buffers pieces) {
  std::string text;
  auto append = [&](std::span<const char> part) { text.append(part.data(), part.size()); };
  uncolor kernel;
  vtr::parse::position at;
  vtr::parse::run_segments(kernel, pieces, append, at);
  return text;
}
// guide: end

std::string forgetful(vtr::parse::testing::buffers pieces) {
  std::string text;
  for (const auto& piece : pieces)
    text += without_colors({&piece, 1});
  return text;
}

template <class Run>
void check(const char* name, Run run) {
  constexpr std::string_view text = "a \x1b[1;31mred\x1b[0m word";
  // guide: call
  const auto bad = vtr::parse::testing::check_splits(text, run, 64); // three pieces too
  if (bad)
    std::printf("%s: wrong when cut after %zu bytes\n", name, bad->first);
  else
    std::printf("%s: right however it is cut\n", name);
  // guide: end
}

int main() {
  check("uncolor", without_colors);
  check("forgetful", forgetful);
}
