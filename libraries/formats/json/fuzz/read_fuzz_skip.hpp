// `json_read_fuzz`'s oracle for `skip()`: where a full read says the skipped value ends.
// Its own header so `json_fuzz_check_test` can test the oracle on hand-built token lists:
// a wrong oracle would let the fuzzer pass a wrong `skip()`.
#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include <vtr/json/reader.hpp>

namespace vtr::json::fuzz {

// One token as a comparable record: its kind and decoded string or number value.
struct item {
  token kind;
  std::string text;
  bool operator==(const item&) const = default;
};

// The index in `items` (a full read's tokens, in order) of the token that ends the value
// a `skip()` at `items[at]` (a key or a begin) passes over: a key's scalar value, else
// the end matching the value's begin. `items.size()` when the read ended (an error, or
// the text's end) before that token.
inline std::size_t skip_end(const std::vector<item>& items, std::size_t at) {
  std::size_t last = at;
  if (items[at].kind == token::key && last + 1 < items.size() &&
      items[last + 1].kind != token::begin_object && items[last + 1].kind != token::begin_array)
    return last + 1;
  // From a key the walk passes the key itself first (neither a begin nor an end).
  for (std::size_t open = 0; last < items.size(); ++last) {
    const token kind = items[last].kind;
    if (kind == token::begin_object || kind == token::begin_array)
      ++open;
    else if ((kind == token::end_object || kind == token::end_array) && --open == 0)
      break;
  }
  return last;
}

} // namespace vtr::json::fuzz
