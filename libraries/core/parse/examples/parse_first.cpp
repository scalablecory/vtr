// A mail as it came from the network, in three pieces. One cut is between CR and LF, the other
// inside the five bytes that end the mail.
#include "mail_text.hpp"
#include <cstdio>
#include <span>
#include <string_view>

int main() {
  constexpr std::string_view first = "Hello,\r", second = "\n..bashrc is back.\r\n.",
                             third = "\r\n";
  const std::span<const char> pieces[] = {first, second, third};

  auto print = [](std::span<const char> text) { std::fwrite(text.data(), 1, text.size(), stdout); };
  if (vtr::parse::run(mail_text{}, pieces, print) != vtr::parse::status::done) {
    std::puts("(the rest of the mail is missing)");
    return 1;
  }
}
