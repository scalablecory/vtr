// Reads a server's settings, and says what is wrong with those that it cannot use.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/json/bind.hpp>

namespace json = vtr::json;

struct settings {
  std::string_view host;
  std::uint16_t port = 0;
  std::optional<int> workers;

  static constexpr auto json = json::fields("host", &settings::host, "port", &settings::port,
                                            "workers", &settings::workers, json::refuse_unknown);
};

void start(std::string_view text) {
  auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const auto wanted = json::read<settings>(text, notes);
  if (!wanted) {
    const std::string_view where = wanted.error().pointer;
    std::printf("settings%.*s: %s\n", static_cast<int>(where.size()), where.data(),
                json::describe(wanted.error().code));
    return;
  }
  std::printf("%.*s, port %d, %d workers\n", static_cast<int>(wanted->host.size()),
              wanted->host.data(), wanted->port, wanted->workers.value_or(4));
}

int main() {
  start(R"({"host": "example.org", "port": 8080})");
  start(R"({"port": 443, "workers": 16, "host": "caf\u00e9.example"})");
  start(R"({"host": "example.org", "port": 80800})");
  start(R"({"host": "example.org", "port": "8080"})");
  start(R"({"host": "example.org", "prot": 8080})");
  start(R"({"host": "example.org"})");
  start(R"({"host": "example.org", port: 8080})");
}
