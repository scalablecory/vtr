// Says where links really go, before anybody follows them. Takes one on each line.
#include <iostream>
#include <print>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

void show(std::string_view link) {
  const auto parts = uri::parse(link);
  if (!parts)
    std::println("no address: {}", uri::explain(link));
  else if (parts->host().empty())
    std::println("{} names no server", link);
  else
    std::println("{} goes to {}", link, parts->host());
}

int main() {
  for (std::string link; std::getline(std::cin, link);)
    show(link);
}
