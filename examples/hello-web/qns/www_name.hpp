// The file names hello_web_qns serves (qns.cpp): which request targets name a file directly
// in the directory it was given, so that no target reaches outside it. Shared with
// tests/www_name_test.cpp.
#pragma once

#include <cstddef>
#include <string_view>

namespace vtr::hello_web_qns {

// The longest name served: NAME_MAX of Linux's file systems.
inline constexpr std::size_t max_name = 255;

// The name `target` asks for: "/NAME" with NAME 1 to max_name characters of letters, digits,
// '-', '_' and '.', and neither "." nor ".."; empty for any other target (answered 404).
// Another '/', a query ('?'), a percent-escape ('%'), a NUL, a space or a non-ASCII byte is
// outside the set, so the name is a single path component in the directory.
constexpr std::string_view www_name(std::string_view target) noexcept {
  if (target.size() < 2 || target.front() != '/')
    return {};
  const std::string_view name = target.substr(1);
  if (name.size() > max_name || name == "." || name == "..")
    return {};
  for (const char c : name) {
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    const bool digit = c >= '0' && c <= '9';
    if (!letter && !digit && c != '-' && c != '_' && c != '.')
      return {};
  }
  return name;
}

} // namespace vtr::hello_web_qns
