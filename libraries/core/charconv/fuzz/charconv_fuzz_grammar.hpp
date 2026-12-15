// `charconv_fuzz`'s oracle for which texts the conversions accept: the double and integer
// grammars, written apart from the library's scanners, and the error each refusal must
// carry. Its own header so `charconv_fuzz_check_test` can test the oracle on hand-picked
// texts: an oracle that accepted what it should refuse would let the fuzzer pass a
// scanner that does the same.
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/charconv/error.hpp>

namespace vtr::charconv::fuzz {

constexpr bool digit(char c) { return c >= '0' && c <= '9'; }

// floating.hpp's grammar: `-?(D+(\.D*)?|\.D+)([eE][+-]?D+)?`.
constexpr bool double_grammar(std::string_view s) {
  std::size_t i = 0;
  if (i < s.size() && s[i] == '-')
    ++i;
  bool any = false;
  for (; i < s.size() && digit(s[i]); ++i)
    any = true;
  if (i < s.size() && s[i] == '.')
    for (++i; i < s.size() && digit(s[i]); ++i)
      any = true;
  if (!any)
    return false;
  if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
    ++i;
    if (i < s.size() && (s[i] == '+' || s[i] == '-'))
      ++i;
    if (i == s.size() || !digit(s[i]))
      return false;
    while (i < s.size() && digit(s[i]))
      ++i;
  }
  return i == s.size();
}

// integer.hpp's grammar: digits only, after a `-` when `sign` allows one.
constexpr bool integer_grammar(std::string_view s, bool sign) {
  if (sign && !s.empty() && s[0] == '-')
    s.remove_prefix(1);
  if (s.empty())
    return false;
  for (const char c : s)
    if (!digit(c))
      return false;
  return true;
}

// The error `to_integer` must return when it refuses `s`: a text in the grammar can only
// be out of its type's range; any other is invalid.
constexpr error integer_refusal(std::string_view s, bool sign) {
  return integer_grammar(s, sign) ? error::out_of_range : error::invalid;
}

} // namespace vtr::charconv::fuzz
