// Cuts a mail at every place into two pieces and into three, and compares what comes out with
// what the whole mail gives: for the parser of mail_text.hpp, and for one that forgets between
// two pieces where it was.
#include "mail_text.hpp"
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/check_splits.hpp>

// guide: check
std::string text_of(vtr::parse::testing::buffers pieces) {
  std::string text;
  auto append = [&](std::span<const char> part) { text.append(part.data(), part.size()); };
  mail_text kernel;
  vtr::parse::position at;
  const auto status = vtr::parse::run_segments(kernel, pieces, append, at);
  return text + (status == vtr::parse::status::done ? "(end)" : "(more)");
}
// guide: end

std::string forgetful(vtr::parse::testing::buffers pieces) {
  std::string text;
  for (const auto& piece : pieces)
    text = text_of({&piece, 1});
  return text;
}

template <class Run>
void check(const char* name, Run run) {
  constexpr std::string_view mail = "Hi,\r\n\r\n..bashrc.\r\n.\r\n";
  // guide: call
  const auto bad = vtr::parse::testing::check_splits(mail, run, 64); // three pieces too
  if (bad)
    std::printf("%s: wrong when cut at byte %zu\n", name, bad->first);
  else
    std::printf("%s: right however it is cut\n", name);
  // guide: end
}

int main() {
  check("text_of", text_of);
  check("forgetful", forgetful);
}
