// Prints a mail while it comes in on standard input, in whatever pieces it comes.
#include "mail_text.hpp"
#include <cerrno>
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
  while (so_far == status::need_more && !std::ferror(stdout)) {
    char buffer[4096];
    const auto got = read(STDIN_FILENO, buffer, sizeof buffer);
    if (got < 0 && errno == EINTR) // a signal came first
      continue;
    if (got < 0)
      return std::perror("the mail cannot be read"), 1;
    if (got == 0)
      return std::fputs("\n(the rest of the mail is missing)\n", stderr), 1;
    std::span<const char> piece(buffer, static_cast<std::size_t>(got));
    so_far = mail.feed(piece, print);
  }
  if (std::ferror(stdout)) // a full disk, behind a > on the command line
    return std::perror("the mail cannot be written"), 1;
  if (so_far == status::failed)
    return std::fputs("\n(a line of it does not end with CR LF)\n", stderr), 1;
}
