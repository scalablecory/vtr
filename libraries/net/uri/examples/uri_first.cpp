// Says where a link really goes, before anybody follows it.
#include <print>
#include <string_view>
#include <vtr/uri/uri.hpp>

namespace uri = vtr::uri;

void show(std::string_view link) {
  std::println("{}", link);
  const auto parts = uri::parse(link);
  if (!parts) {
    std::println("  not an address");
    return;
  }
  const auto server = uri::parse_authority(parts->authority);
  if (!server || server->host.empty()) {
    if (parts->has_scheme)
      std::println("  {}, and no server", parts->scheme);
    else if (parts->has_authority)
      std::println("  broken: no server after the //");
    else
      std::println("  a place on the site where it stands");
    return;
  }
  std::println("  goes to {}", server->host);
  if (server->has_port)
    std::println("  at port {}", server->port);
  if (server->has_userinfo) // "name:password"
    std::println("  as {}", server->userinfo.substr(0, server->userinfo.find(':')));
}

int main() {
  show("https://www.mybank.example@login.example/account?from=mail");
  show("http://[2001:db8::7]:8080/status");
  show("/news/today.html");
  show("mailto:ann@example.com");
  show("https:/login.example/account");
  show("///login.example/account");
  show("localhost:8080/status");
  show("https://example.com/my report.pdf");
}
