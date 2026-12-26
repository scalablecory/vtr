// Prints a mail while it comes in on standard input, in whatever pieces it comes.
#include "mail_text.hpp"
#include <cstdio>
#include <span>
#include <unistd.h>
#include <vtr/parse/feeder.hpp>

int main() {
  using vtr::parse::status;
  const auto print = [](std::span<const char> text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout); // so that you see each piece as it comes
  };

  vtr::parse::feeder<mail_text> mail;
  status so_far = status::need_more;
  while (so_far == status::need_more) {
    char buffer[4096];
    const auto got = read(STDIN_FILENO, buffer, sizeof buffer);
    if (got <= 0) {
      std::puts("\n(the rest of the mail is missing)");
      return 1;
    }
    std::span<const char> piece(buffer, static_cast<std::size_t>(got));
    so_far = mail.feed(piece, print);
  }
  if (so_far == status::failed) {
    std::puts("\n(a line of it does not end with CR LF)");
    return 1;
  }
}
