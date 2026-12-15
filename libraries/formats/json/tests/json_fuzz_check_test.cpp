// `json_read_fuzz`'s oracle for `skip()` (`fuzz/read_fuzz_skip.hpp`), on hand-built
// token lists: the fuzzer can only find a wrong `skip()` if this says where the skipped
// value really ends.
#include "../fuzz/read_fuzz_skip.hpp"
#include <cstddef>
#include <vector>
#include <vtr/testing/testing.hpp>

using vtr::json::token;
using vtr::json::fuzz::item;
using vtr::json::fuzz::skip_end;

namespace {

std::vector<item> tokens(std::initializer_list<token> kinds) {
  std::vector<item> items;
  for (const token kind : kinds)
    items.push_back({kind, ""});
  return items;
}

} // namespace

TEST_CASE("json fuzz check: a key's scalar value ends at the value") {
  // {"a":1,"b":2}
  const auto items = tokens({token::begin_object, token::key, token::number, token::key,
                             token::number, token::end_object});
  CHECK_EQ(skip_end(items, 1), std::size_t{2});
  CHECK_EQ(skip_end(items, 3), std::size_t{4});
}

TEST_CASE("json fuzz check: a key's container value ends at its matching end") {
  // {"a":[[1],{"b":2}],"c":3}
  const auto items =
      tokens({token::begin_object, token::key, token::begin_array, token::begin_array,
              token::number, token::end_array, token::begin_object, token::key, token::number,
              token::end_object, token::end_array, token::key, token::number, token::end_object});
  CHECK_EQ(skip_end(items, 1), std::size_t{10}); // not the nested ends at 5 or 9
  CHECK_EQ(skip_end(items, 2), std::size_t{10}); // from the begin itself
  CHECK_EQ(skip_end(items, 3), std::size_t{5});
  CHECK_EQ(skip_end(items, 0), std::size_t{13}); // the whole text
}

TEST_CASE("json fuzz check: a value cut off by an error or the end has no end in the read") {
  // {"a":[1,  then an error
  const auto cut = tokens({token::begin_object, token::key, token::begin_array, token::number});
  CHECK_EQ(skip_end(cut, 1), cut.size());
  CHECK_EQ(skip_end(cut, 0), cut.size());
  // {"a":  then an error: the key is the last token
  const auto key_last = tokens({token::begin_object, token::key});
  CHECK_EQ(skip_end(key_last, 1), key_last.size());
}
