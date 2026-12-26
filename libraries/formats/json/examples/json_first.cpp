// Reads a server's settings from a file, and says what is wrong with those that it cannot
// use: json_first server.json
#include <cstdint>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  int workers = 4;

  static constexpr auto json =
      json::members(json::or_default(&settings::workers), json::refuse_unknown);
};

int main(int argc, char** argv) {
  const char* name = argc > 1 ? argv[1] : "server.json";
  std::ifstream file(name, std::ios::binary);
  if (!file) {
    std::println("{}: cannot be opened", name);
    return 1;
  }
  const std::string text(std::istreambuf_iterator<char>(file), {});

  const auto wanted = json::read<settings>(text);
  if (!wanted) {
    std::println("{}:{}", name, json::explain(text, wanted.error()));
    return 1;
  }
  std::println("{}, port {}, {} workers", wanted->host, wanted->port, wanted->workers);
}
