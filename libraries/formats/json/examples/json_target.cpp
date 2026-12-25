// A backup tool: reads its settings and shows the place that is wrong, saves them again, and
// asks a weather service's answer when it will freeze.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct folder {
  std::string path;
  std::vector<std::string> skip;
  static constexpr auto json = json::members();
};

struct settings {
  std::string target;
  std::uint16_t keep_days = 30;
  std::vector<folder> folders;
  static constexpr auto json =
      json::members(json::or_default(&settings::keep_days), json::refuse_unknown);
};

void use(std::string_view file, std::string_view text) {
  const auto wanted = json::read<settings>(text);
  if (!wanted) {
    std::println("{}:{}", file, json::explain(text, wanted.error()));
    return;
  }
  std::println("to {}, for {} days", wanted->target, wanted->keep_days);
  for (const folder& f : wanted->folders)
    std::println("  {}, without {} kinds of files", f.path, f.skip.size());
}

struct hour {
  std::string at;
  double temperature = 0;
  static constexpr auto json = json::members();
};

void frost(std::string_view answer) {
  if (const auto now = json::read_at<double>(answer, "/now/temperature"))
    std::println("now {} degrees", *now);
  for (const auto& next : json::each<hour>(answer, "/hours")) {
    if (!next) {
      std::println("no more: {}", json::explain(answer, next.error()));
      return;
    }
    if (next->temperature < 0)
      std::println("{} degrees at {}", next->temperature, next->at);
  }
}

int main() {
  use("good.json", R"({
  "target": "/mnt/disk",
  "folders": [
    {"path": "/home", "skip": ["*.o", "*.tmp"]},
    {"path": "/etc", "skip": []}
  ]
})");
  use("type.json", R"({
  "target": "/mnt/disk",
  "folders": [
    {"path": "/home", "skip": ["*.o"]},
    {"path": "/etc", "skip": "*.tmp"}
  ]
})");
  use("typo.json", R"({"target": "/mnt/disk", "keep_day": 7, "folders": []})");

  settings mine{.target = "/mnt/disk", .folders = {{"/home", {"*.o"}}}};
  std::println("{}", json::to_text(mine, json::indented));

  frost(R"({
  "now": {"sky": "snow", "temperature": -3.5},
  "hours": [
    {"at": "09:00", "temperature": -4, "sky": "snow"},
    {"at": "12:00", "temperature": 2.5, "sky": "clear"}
  ]
})");
}
