// A backup tool: reads its settings, shows the place that is wrong, and saves them again.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

// guide: settings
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
// guide: end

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
  use("missing.json", R"({
  "target": "/mnt/disk",
  "folders": [
    {"path": "/home"}
  ]
})");
  use("comma.json", R"({
  "target": "/mnt/disk"
  "folders": []
})");
  use("half.json", "{\n  \"target\": \"/mnt/disk\",\n  \"fold");
  use("empty.json", "");

  // guide: save
  settings mine{.target = "/mnt/disk", .folders = {{"/home", {"*.o"}}}};
  std::println("{}", json::to_text(mine, json::indented));
  // guide: end
}
