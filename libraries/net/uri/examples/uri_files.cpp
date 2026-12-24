// Finds the file for a request, and never one outside the folder that is served.
#include <algorithm>
#include <cstddef>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

namespace uri = vtr::uri;

// guide: files
// Whether a file may be asked for by this name: a to z in both cases, digits, '-', '_',
// and '.' between them. So never "", "..", ".env", "a/b" or "c:\boot.ini".
bool plain_name(std::string_view name) {
  const auto plain = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == '.';
  };
  return !name.empty() && name.front() != '.' && name.back() != '.' &&
         std::ranges::all_of(name, plain);
}

// The file for a request's target, below `folder`. Empty: answer 404. An empty folder would
// be the whole disk, as the file's name then begins with '/': write "." for the current one.
std::optional<std::string> file_for(std::string_view folder, std::string_view target) {
  const auto parts = uri::parse_target(target, "GET");
  if (!parts || folder.empty())
    return std::nullopt;
  std::string path(parts->ref.path); // the names below are views into it
  if (path.empty() || path.back() == '/')
    path += path.empty() ? "/index.html" : "index.html";
  std::string file(folder);
  for (const std::string_view raw : uri::path_segments(path)) {
    std::byte room[256]; // enough for an escaped name of 150 letters
    vtr::alloc::arena arena(room);
    const auto name = uri::decode(raw, arena);
    if (!name || !plain_name(*name))
      return std::nullopt;
    file += '/';
    file += *name;
  }
  return file;
}
// guide: end

int main() {
  for (const std::string_view target :
       {"/", "/news/", "/img/logo%2Dsmall.png?v=3", "/../etc/passwd", "/%2e%2e/%2e%2e/etc/passwd",
        "/img%2F..%2F..%2Fetc%2Fpasswd", "/index.html%00.png", "/.git/config", "//",
        "http://www.example"})
    std::println("{} -> {}", target, file_for("/srv/www", target).value_or("404"));
}
