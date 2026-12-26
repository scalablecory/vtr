// `json_read_fuzz`'s oracle for `skip()` (`fuzz/read_fuzz_skip.hpp`), on hand-built
// token lists: the fuzzer can only find a wrong `skip()` if this says where the skipped
// value really ends. And `json_bind_fuzz`'s checks (`fuzz/bind_fuzz_check.hpp`) on texts
// that are taken, refused and broken, and on a text for a person that is not harmless.
#include "../fuzz/bind_fuzz_check.hpp"
#include "../fuzz/read_fuzz_skip.hpp"
#include <cstddef>
#include <string>
#include <string_view>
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

TEST_CASE("json fuzz check: every way to read a text agrees, and is seen to") {
  using namespace vtr::json::fuzz;
  constexpr std::string_view good =
      R"({"parts":[{"name":"a\n","counts":[1,2,3],"ratio":0.5},{"name":"","kind":"plain"}],)"
      R"("weights":{"b":0.1,"a":2},"flags":[true]})";
  CHECK(vtr::json::read<kept>(good).has_value()); // so that the checks see values
  for (const std::string_view text :
       {good, std::string_view(R"({"parts":[{"name":1}]})"), std::string_view("{\"parts\":["),
        std::string_view(R"({"parts":[{"name":"","kind":"round"}],"flags":[true]})")}) {
    const char* const wrong = check_struct(text);
    CHECK_EQ(std::string_view(wrong == nullptr ? "" : wrong), std::string_view());
  }
  for (const std::string_view at : {"/parts", "/weights", "/x", "parts", ""}) {
    const char* const wrong = check_list(good, at);
    CHECK_EQ(std::string_view(wrong == nullptr ? "" : wrong), std::string_view());
  }
}

TEST_CASE("json fuzz check: each goes as deep as read_at of the list") {
  for (std::size_t levels = 60; levels < 100; ++levels) {
    const std::string text = std::string(levels, '[') + std::string(levels, ']');
    const char* wrong = vtr::json::fuzz::check_list(text, "no pointer");
    CHECK_EQ(std::string_view(wrong == nullptr ? "" : wrong), std::string_view());
    // In a member that is skipped, read takes fewer levels than read_at, and both are right.
    wrong = vtr::json::fuzz::check_struct(R"({"parts":[{"x":)" + text.substr(40));
    CHECK_EQ(std::string_view(wrong == nullptr ? "" : wrong), std::string_view());
  }
}

TEST_CASE("json fuzz check: a text that a terminal obeys is not harmless") {
  using vtr::json::fuzz::harmless;
  CHECK(harmless("1:2: \xc3\xbc\n  ^"));
  CHECK(!harmless("\x1b[2J"));
  CHECK(!harmless("\x7f"));
  CHECK(!harmless("\xc2\x9b"));
  CHECK(!harmless("\xff"));
  vtr::json::mistake here;
  vtr::json::mistake there;
  CHECK(vtr::json::fuzz::same(here, there));
  there.offset = 1;
  CHECK(!vtr::json::fuzz::same(here, there));
  there = here;
  there.pointer = "/a";
  CHECK(!vtr::json::fuzz::same(here, there));
  there = here;
  there.names = "a, b";
  CHECK(!vtr::json::fuzz::same(here, there));
}
