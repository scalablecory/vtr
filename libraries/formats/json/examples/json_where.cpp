// Shows the line of a backup tool's settings that cannot be used, and the place in it.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/json/bind.hpp>

namespace json = vtr::json;

// guide: settings
struct folder {
  std::string_view path;
  json::bounded<std::string_view, 8> skip;
  static constexpr auto json = json::fields("path", &folder::path, "skip", &folder::skip);
};

struct settings {
  std::string_view target;
  std::optional<std::uint16_t> keep_days;
  json::bounded<folder, 20> folders;
  static constexpr auto json = json::fields("target", &settings::target, "keep_days",
                                            &settings::keep_days, "folders", &settings::folders);
};

void print(const settings& s) {
  std::printf("to %.*s, for %d days\n", static_cast<int>(s.target.size()), s.target.data(),
              s.keep_days.value_or(30));
  for (const folder& f : s.folders)
    std::printf("  %.*s, without %d kinds of files\n", static_cast<int>(f.path.size()),
                f.path.data(), static_cast<int>(f.skip.size()));
}
// guide: end

// guide: complain
void complain(const char* file, std::string_view text, const json::read_failure& why) {
  const std::string_view before = text.substr(0, why.offset);
  const auto line = 1 + std::ranges::count(before, '\n');
  const std::size_t start = before.rfind('\n') + 1; // 0 in the first line
  const std::size_t column = why.offset - start;
  std::printf("%s:%d:%d: %s", file, static_cast<int>(line), static_cast<int>(column + 1),
              json::describe(why.code));
  if (!why.pointer.empty())
    std::printf(" (%.*s)", static_cast<int>(why.pointer.size()), why.pointer.data());
  std::puts("");
  const std::string_view rest = text.substr(start);
  const std::string_view shown = rest.substr(0, rest.find('\n'));
  if (!shown.empty())
    std::printf("  %.*s\n  %*s\n", static_cast<int>(shown.size()), shown.data(),
                static_cast<int>(column + 1), "^");
}

bool use(const char* file, std::string_view text) {
  auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const auto wanted = json::read<settings>(text, notes);
  if (wanted)
    print(*wanted);
  else
    complain(file, text, wanted.error());
  return wanted.has_value();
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
  use("half.json", R"({
  "target": "/mnt/disk",
  "fold)");
  use("empty.json", "");
}
