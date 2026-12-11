// Reads test-vector files in the CAVP response layout (NIST's .rsp files, and Wycheproof
// files converted by tools/crypto-vectors/wycheproof.py): `[name = value]` or `[name]`
// lines set the group's parameters, `name = value` lines fill a case, blank lines end a
// case, `#` starts a comment. Hosted test code: it allocates freely.
#pragma once

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace vtr::crypto::testing {

#ifndef VTR_CRYPTO_VECTORS
#error "VTR_CRYPTO_VECTORS (the vectors directory) is set by the test's CMake target"
#endif
inline const std::string vector_dir = VTR_CRYPTO_VECTORS;

struct vector_case {
  std::map<std::string, std::string> group;
  std::map<std::string, std::string> fields;
  bool has(const std::string& k) const { return fields.count(k) != 0; }
  const std::string& operator[](const std::string& k) const {
    static const std::string none;
    const auto i = fields.find(k);
    if (i != fields.end())
      return i->second;
    const auto g = group.find(k);
    return g != group.end() ? g->second : none;
  }
};

inline std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos)
    return {};
  const auto e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// Every case of `file` (relative to vector_dir). An empty result means the file was not
// found: the caller REQUIREs a count, so a missing file fails rather than passes.
inline std::vector<vector_case> read_vectors(const std::string& file) {
  std::ifstream in(vector_dir + "/" + file);
  std::vector<vector_case> out;
  std::map<std::string, std::string> group;
  vector_case cur;
  bool group_open = false; // the last line was a group line: the next one starts anew
  auto flush = [&] {
    if (!cur.fields.empty()) {
      cur.group = group;
      out.push_back(cur);
    }
    cur.fields.clear();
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
      if (!group_open)
        group.clear();
      group_open = true;
      const std::string body = line.substr(1, line.size() - 2);
      const auto eq = body.find('=');
      if (eq == std::string::npos)
        group[trim(body)] = "";
      else
        group[trim(body.substr(0, eq))] = trim(body.substr(eq + 1));
      continue;
    }
    group_open = false;
    const auto eq = line.find('=');
    if (eq == std::string::npos) {
      cur.fields[line] = ""; // a bare word, as CAVP's FAIL
      continue;
    }
    // A name repeated within a case (the DRBG files' two AdditionalInput lines) is kept
    // as name#2, name#3, ...
    std::string name = trim(line.substr(0, eq));
    for (int n = 2; cur.fields.count(name) != 0; ++n)
      name = trim(line.substr(0, eq)) + "#" + std::to_string(n);
    cur.fields[name] = trim(line.substr(eq + 1));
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
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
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

} // namespace vtr::crypto::testing
