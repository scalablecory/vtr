// A reference for proactive negotiation (RFC 9110 12.5.1, 12.4.2), written apart from
// src/negotiate.cpp for web_accept_fuzz to compare the router against, and unit-tested by
// tests/web_accept_reference_test.cpp. It reads an Accept field value one character at a
// time into its list elements (commas outside a quoted-string), each into its media range
// and parameters, and rates a media type by the rules negotiate.hpp states:
//   - an element is "type/subtype", "type/*" or "*/*" (tokens; OWS around it), then
//     parameters after ';' (an empty one skipped);
//   - the weight is a "q" parameter (either case): "0" or "1" with up to three decimals
//     after a '.', "1" only with zeros; a weight that does not parse drops the element,
//     and what follows the weight is accept-ext, ignored;
//   - a parameter before the weight makes the range match no type (a route names none);
//   - an element that does not parse is skipped;
//   - the most specific matching range rates the type (the type itself, then "type/*",
//     then "*/*"), the first among equals; none matching rates it 0.
// Repeated Accept fields are one list (RFC 9110 5.3): the best range over all of them.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace web_fuzz {

// How a range rated a type: 0 none, 1 "*/*", 2 "type/*", 3 the type; weight in thousandths.
struct rating {
  int specificity = 0;
  int weight = 0;
};

// One list element: its range and parameters (each trimmed), or `parsed` false.
struct element {
  bool parsed = false;
  std::string type, subtype;
  int weight = 1000;
  bool other_parameter = false; // a parameter before the weight
};

inline bool is_space(char c) { return c == ' ' || c == '\t'; }

inline bool is_tchar(char c) {
  if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
    return true;
  for (const char t : std::string_view("!#$%&'*+-.^_`|~"))
    if (c == t)
      return true;
  return false;
}

inline bool is_token(std::string_view s) {
  if (s.empty())
    return false;
  for (const char c : s)
    if (!is_tchar(c))
      return false;
  return true;
}

inline std::string trimmed(std::string_view s) {
  std::size_t from = 0, to = s.size();
  while (from < to && is_space(s[from]))
    ++from;
  while (to > from && is_space(s[to - 1]))
    --to;
  return std::string(s.substr(from, to - from));
}

inline char lowered(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

inline bool same_without_case(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lowered(a[i]) != lowered(b[i]))
      return false;
  return true;
}

// Splits `text` at each `sep` outside a quoted-string (a '\' in one escapes the next byte).
inline std::vector<std::string> split_outside_quotes(std::string_view text, char sep) {
  std::vector<std::string> parts(1);
  bool in_quotes = false, escaped = false;
  for (const char c : text) {
    if (in_quotes) {
      if (escaped)
        escaped = false;
      else if (c == '\\')
        escaped = true;
      else if (c == '"')
        in_quotes = false;
    } else if (c == '"') {
      in_quotes = true;
    } else if (c == sep) {
      parts.emplace_back();
      continue;
    }
    parts.back().push_back(c);
  }
  return parts;
}

// A qvalue in thousandths, or -1.
inline int qvalue_of(std::string_view v) {
  if (v == "0" || v == "1")
    return v == "1" ? 1000 : 0;
  if (v.size() < 2 || v.size() > 5 || v[1] != '.' || (v[0] != '0' && v[0] != '1'))
    return -1;
  int thousandths = 0;
  for (std::size_t i = 2; i < 5; ++i) {
    const char c = i < v.size() ? v[i] : '0';
    if (c < '0' || c > '9' || (v[0] == '1' && c != '0'))
      return -1;
    thousandths = thousandths * 10 + (c - '0');
  }
  return v[0] == '1' ? 1000 : thousandths;
}

inline element parse_element(std::string_view text) {
  element out;
  const std::vector<std::string> parts = split_outside_quotes(text, ';');
  const std::string range = trimmed(parts[0]);
  const std::size_t slash = range.find('/');
  if (slash == std::string::npos)
    return out;
  out.type = range.substr(0, slash);
  out.subtype = range.substr(slash + 1);
  if (!is_token(out.type) || !is_token(out.subtype) || (out.type == "*" && out.subtype != "*"))
    return out;
  for (std::size_t i = 1; i < parts.size(); ++i) {
    const std::string param = trimmed(parts[i]);
    if (param.empty())
      continue;
    if (param.size() >= 2 && (param[0] == 'q' || param[0] == 'Q') && param[1] == '=') {
      out.weight = qvalue_of(std::string_view(param).substr(2));
      if (out.weight < 0)
        return out;
      break;
    }
    if (param == "q" || param == "Q")
      return out; // a weight without a value
    out.other_parameter = true;
    break;
  }
  out.parsed = true;
  return out;
}

// How the Accept field values `fields` (each one field line) rate `type`.
inline rating rate(const std::vector<std::string_view>& fields, std::string_view type) {
  const std::size_t slash = type.find('/');
  const std::string_view ttype = type.substr(0, slash);
  const std::string_view tsub = slash == std::string_view::npos ? "" : type.substr(slash + 1);
  rating best;
  for (const std::string_view field : fields)
    for (const std::string& text : split_outside_quotes(field, ',')) {
      const element e = parse_element(text);
      if (!e.parsed || e.other_parameter)
        continue;
      int specificity = 0;
      if (e.type == "*")
        specificity = 1;
      else if (same_without_case(e.type, ttype))
        specificity = e.subtype == "*" ? 2 : same_without_case(e.subtype, tsub) ? 3 : 0;
      if (specificity > best.specificity)
        best = {specificity, e.weight};
    }
  return best;
}

} // namespace web_fuzz
