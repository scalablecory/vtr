// How much of a program's parts goes into its log, from a file that a person writes.
#include <map>
#include <print>
#include <string>
#include <string_view>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

// guide: names
enum class level { debug, info, error };
constexpr auto json_names(level) {
  return json::names("debug", level::debug, "info", level::info, "error", level::error);
}

struct logging {
  level everything = level::info;
  std::map<std::string, level> parts;
  static constexpr auto json =
      json::members(json::or_default(&logging::everything, &logging::parts));
};

void take(std::string_view text) {
  if (const auto wanted = json::read<logging>(text))
    std::println("{}", json::to_text(*wanted));
  else
    std::println("logging:{}", json::explain(text, wanted.error()));
}
// guide: end

int main() {
  take(R"({"parts": {"network": "debug"}})");
  take(R"({"everything": "error", "parts": {"network": "verbose"}})");
}
