// Reads a server's settings, and says what is wrong with those that it cannot use.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  int workers = 4;

  static constexpr auto json =
      json::members(json::or_default(&settings::workers), json::refuse_unknown);
};

void start(std::string_view text) {
  if (const auto wanted = json::read<settings>(text))
    std::println("{}, port {}, {} workers", wanted->host, wanted->port, wanted->workers);
  else
    std::println("settings:{}", json::explain(text, wanted.error()));
}

int main() {
  start(R"({"host": "example.org", "port": 8080})");
  start(R"({"port": 443, "workers": 16, "host": "caf\u00e9.example"})");
  start(R"({"host": "example.org", "port": 80800})");
  start(R"({"host": "example.org", "port": "8080"})");
  start(R"({"host": "example.org", "prot": 8080})");
  start(R"({"host": "example.org"})");
}
