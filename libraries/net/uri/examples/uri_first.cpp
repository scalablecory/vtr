// Says which server each link names, before anybody follows it. Takes one link on a line.
#include <cstdio>
#include <exception>
#include <iostream>
#include <print>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

bool show(std::string_view link) {
  const auto parts = uri::parse(link);
  if (!parts)
    std::println("no address: {}", uri::explain(link));
  else if (parts->host().empty())
    std::println("{} names no server", link);
  else
    std::println("{} goes to {}", link, parts->host());
  return parts.has_value();
}

int main(int argc, char**) try {
  if (argc > 1)
    return std::puts("usage: uri_first < LINKS, one on each line"), 1;
  bool good = true;
  for (std::string link; std::getline(std::cin, link);) {
    if (link.ends_with('\r')) // a file from Windows
      link.pop_back();
    if (link.size() >= 4095) { // a terminal cuts a line there, and the server may come later
      std::println("too long to tell where it goes");
      good = false;
    } else if (!link.empty()) {
      good = show(link) && good;
    }
  }
  if (std::ferror(stdin))
    return std::perror("the links cannot be read"), 1;
  if (std::fflush(stdout) != 0 || std::ferror(stdout))
    return std::fputs("the answers cannot be written\n", stderr), 1;
  return good ? 0 : 1;
} catch (const std::exception& e) { // what `println` throws when a disk is full
  std::fprintf(stderr, "the answers cannot be written: %s\n", e.what());
  return 1;
}
