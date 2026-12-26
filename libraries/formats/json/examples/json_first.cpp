// Reads a server's settings from a file, or says where the file has a mistake:
// json_first server.json
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  unsigned workers = 4;

  static constexpr auto json =
      json::members(json::or_default(&settings::workers), json::refuse_unknown);
};

int main(int argc, char** argv) {
  const char* name = argc > 1 ? argv[1] : "server.json";
  std::ifstream file(name, std::ios::binary);
  std::ostringstream all;
  if (!file || !(all << file.rdbuf())) {
    std::println("{}: cannot be read, or is empty", name);
    return 1;
  }
  const std::string text = all.str();

  const auto wanted = json::read<settings>(text);
  if (!wanted) {
    std::println("{}:{}", name, json::explain(text, wanted.error()));
    return 1;
  }
  std::println("{}, port {}, {} workers", wanted->host, wanted->port, wanted->workers);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the settings"), 1;
}
