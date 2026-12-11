// Reads tests/vectors/rfc8448.txt (RFC 8448's traces, extracted by
// tools/crypto-vectors/rfc8448.py) and the other `name = value` vector files: `[section =
// NAME]` opens a section, blank lines end a step, `#` starts a comment. Hosted test code:
// it allocates freely.
#pragma once

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace vtr::tls::testing {

#ifndef VTR_TLS_VECTORS
#error "VTR_TLS_VECTORS (the vectors directory) is set by the test's CMake target"
#endif
inline const std::string vector_dir = VTR_TLS_VECTORS;

struct step {
  std::string section;
  std::string text; // "server derive secret ..." (the `step` line), or "" for plain cases
  std::map<std::string, std::string> fields;
  bool has(const std::string& k) const { return fields.count(k) != 0; }
  const std::string& operator[](const std::string& k) const {
    static const std::string none;
    const auto i = fields.find(k);
    return i == fields.end() ? none : i->second;
  }
  bool starts(const std::string& prefix) const { return text.rfind(prefix, 0) == 0; }
  bool contains(const std::string& s) const { return text.find(s) != std::string::npos; }
};

inline std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos)
    return {};
  const auto e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// Every step of `file`; empty when the file is missing (callers REQUIRE a count).
inline std::vector<step> read_steps(const std::string& file) {
  std::ifstream in(vector_dir + "/" + file);
  std::vector<step> out;
  std::string section;
  step cur;
  bool open = false;
  auto flush = [&] {
    if (open) {
      cur.section = section;
      out.push_back(cur);
    }
    cur = step{};
    open = false;
  };
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (!line.empty() && line[0] == '#')
      continue;
    if (line.empty()) {
      flush();
      continue;
    }
    if (line.front() == '[' && line.back() == ']') {
      flush();
      const std::string body = line.substr(1, line.size() - 2);
      section = trim(body.substr(body.find('=') + 1));
      continue;
    }
    const auto eq = line.find(" =");
    const std::string key = trim(line.substr(0, eq));
    const std::string value = eq == std::string::npos ? "" : trim(line.substr(eq + 2));
    open = true;
    if (key == "step")
      cur.text = value;
    else
      cur.fields[key] = value;
  }
  flush();
  return out;
}

inline std::vector<std::byte> hex(const std::string& s) {
  std::vector<std::byte> out;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    return c - 'A' + 10;
  };
  for (std::size_t i = 0; i + 1 < s.size(); i += 2)
    out.push_back(static_cast<std::byte>(nib(s[i]) * 16 + nib(s[i + 1])));
  return out;
}

inline std::string to_hex(std::span<const std::byte> b) {
  std::string s;
  char buf[3];
  for (auto x : b) {
    std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>(x));
    s += buf;
  }
  return s;
}

} // namespace vtr::tls::testing
