// memcached's answers read in the slow and plain way, for the tests and the fuzz target to hold
// the library's reader against: the whole text is there, and each step copies what it looks at.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/memcached/wire.hpp>

namespace plain {

using vtr::memcached::answer;

struct reading {
  answer::kind what = answer::kind::broken;
  std::uint64_t size = 0;
  std::optional<std::uint32_t> number = {};
  std::string value = {};
  std::uint64_t token = 0; // of a place
  std::string key = {};
};

// A number up to `most`, whose digits are compared as text.
inline std::optional<std::uint64_t> number_of(const std::string& text, std::uint64_t most) {
  if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  const std::string digits =
      text.substr(text.find_first_not_of('0') == std::string::npos ? text.size() - 1
                                                                   : text.find_first_not_of('0'));
  const std::string last = std::to_string(most);
  if (digits.size() > last.size() || (digits.size() == last.size() && digits > last))
    return std::nullopt;
  return std::stoull(digits);
}
inline constexpr std::uint64_t most_number = 0xffff'ffff;

inline std::vector<std::string> words_of(const std::string& line) {
  std::vector<std::string> out;
  std::string word;
  for (const char each : line + " ") {
    if (each != ' ')
      word += each;
    else
      out.push_back(std::exchange(word, {}));
  }
  return out;
}

inline reading read(const std::string& text, std::size_t most_value) {
  using enum answer::kind;
  const std::size_t end = text.find('\n');
  if (end == std::string::npos)
    return {.what = text.size() >= vtr::memcached::most_line ? broken : more};
  if (end >= vtr::memcached::most_line || end == 0 || text[end - 1] != '\r')
    return {};
  const std::string line = text.substr(0, end - 1);
  reading out{.what = broken, .size = end + 1};
  const std::vector<std::string> words = words_of(line);
  if (words[0] == "SERVER_ERROR") {
    out.what = refused;
    return out;
  }
  if (line == "ERROR Too many open connections") {
    out.what = crowded;
    return out;
  }
  const bool has_value = words[0] == "VA";
  std::uint64_t length = 0;
  if (has_value) {
    const auto told = words.size() < 2 ? std::nullopt : number_of(words[1], std::uint64_t{1} << 30);
    if (!told)
      return {};
    length = *told;
  }
  std::optional<std::uint64_t> token;
  bool first = false, later = false;
  for (std::size_t i = has_value ? 2 : 1; i < words.size(); ++i) {
    const std::string& word = words[i];
    first = first || word == "W";
    later = later || word == "Z";
    if (word.starts_with('k')) {
      if (!out.key.empty())
        return {};
      out.key = word.substr(1);
    }
    if (word.starts_with('O')) {
      const auto number = number_of(word.substr(1), most_number);
      if (out.number || !number)
        return {};
      out.number = static_cast<std::uint32_t>(*number);
    }
    if (word.starts_with('c')) {
      if (token || !number_of(word.substr(1), UINT64_MAX))
        return {};
      token = number_of(word.substr(1), UINT64_MAX);
    }
  }
  if (words[0] == "HD")
    out.what = done;
  else if (words[0] == "EN")
    out.what = missing;
  else if (words[0] == "NF")
    out.what = not_found;
  else if (words[0] == "NS" || words[0] == "EX")
    out.what = not_kept;
  else if (words[0] == "MN")
    out.what = alive;
  else if (!has_value)
    return {};
  if (!has_value)
    return out;
  out.size += length + 2;
  if (length > most_value) {
    out.what = too_large;
    return out;
  }
  if (text.size() < out.size)
    return {.what = more, .size = out.size};
  if (text.substr(end + 1 + length, 2) != "\r\n")
    return {};
  out.what = value;
  out.value = text.substr(end + 1, length);
  if (length == 0 && (first || later))
    out.what = first && token ? place : missing;
  if (out.what == place)
    out.token = *token;
  return out;
}

} // namespace plain
