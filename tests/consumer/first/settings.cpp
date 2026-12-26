// Reads a server's settings from JSON, and says what is wrong with those it cannot use.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  static constexpr auto json = json::members();
};

void start(std::string_view text) {
  if (const auto wanted = json::read<settings>(text))
    std::println("{}, port {}", wanted->host, wanted->port);
  else
    std::println("settings:{}", json::explain(text, wanted.error()));
}

int main() {
  start(R"({"host": "example.org", "port": 8080})");
  start(R"({"host": "example.org", "port": 80800})");
}
