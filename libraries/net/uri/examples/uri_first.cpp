// Says where a link really goes, before anybody follows it.
#include <print>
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
  show("https://www.mybank.example@login.example/account");
  show("http://[2001:db8::7]:8080/status");
  show("/news/today.html");
  show("mailto:ann@example.com");
  show("https:/login.example/account");
  show("localhost:8080/status");
  show("https://example.com/my report.pdf");
  show("https://ann:secret@example.com/100%");
}
