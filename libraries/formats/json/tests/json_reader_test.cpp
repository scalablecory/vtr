// The reader's tokens, raw and decoded strings, skipping, depth, offsets and paths, and the
// string and pointer helpers. Conformance to the grammar is json_conformance_test.cpp.
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/pointer.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/string.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::json;
using namespace std::literals;

namespace {

using path_reader = basic_reader<reader_options{.track_path = true}>;

// Every token of `text` up to end or error, each as its kind letter and text.
std::string tokens_of(std::string_view text) {
  reader r(text);
  std::string out;
  for (;;) {
    const token t = r.next();
    static constexpr const char* names[] = {"{", "}", "[", "]", "K", "S",
                                            "N", "T", "F", "0", "$", "!"};
    out += names[static_cast<int>(t)];
    if (t == token::key || t == token::string || t == token::number)
      out += "(" + std::string(r.text()) + ")";
    if (t == token::end || t == token::error)
      return out;
  }
}

// The current path as a JSON Pointer.
std::string pointer_of(const path_reader& r) {
  char buf[256];
  const auto p = format_pointer(r.path(), buf);
  REQUIRE(p.has_value());
  return std::string(*p);
}

} // namespace

TEST_CASE("json reader: tokens come in document order with their text") {
  CHECK_EQ(tokens_of(R"({"a":[1,-2.5e3,"x",true,false,null],"b":{}})"),
           "{K(a)[N(1)N(-2.5e3)S(x)TF0]K(b){}}$");
  CHECK_EQ(tokens_of("[]"), "[]$");
  CHECK_EQ(tokens_of(" 7 "), "N(7)$");
  CHECK_EQ(tokens_of(R"(["a\nb"])"), R"([S(a\nb)]$)"); // raw: the escape undecoded
}

TEST_CASE("json reader: after end or an error, next keeps returning it") {
  reader done("1");
  CHECK(done.next() == token::number);
  CHECK(done.next() == token::end);
  CHECK(done.next() == token::end);
  CHECK(!done.failure().has_value());
  reader bad("[1,]");
  CHECK(bad.next() == token::begin_array);
  CHECK(bad.next() == token::number);
  CHECK(bad.next() == token::error);
  CHECK(bad.next() == token::error);
  CHECK(bad.failure() == error::unexpected_character);
  CHECK_EQ(bad.offset(), std::size_t{3});
  CHECK(bad.text().empty());
}

TEST_CASE("json reader: offset names the token, or the byte that is wrong") {
  reader r(R"(  {"key": "v\x"})");
  CHECK(r.next() == token::begin_object);
  CHECK_EQ(r.offset(), std::size_t{2});
  CHECK(r.next() == token::key);
  CHECK_EQ(r.offset(), std::size_t{3});
  CHECK(r.next() == token::error);
  CHECK(r.failure() == error::invalid_escape);
  CHECK_EQ(r.offset(), std::size_t{12}); // the backslash
  reader utf("[\"ab\xc3\"]"sv);
  CHECK(utf.next() == token::begin_array);
  CHECK(utf.next() == token::error);
  CHECK(utf.failure() == error::invalid_utf8);
  CHECK_EQ(utf.offset(), std::size_t{4});
}

TEST_CASE("json reader: UTF-8 in strings is checked against Unicode's Table 3-7") {
  // Each row's first and last well-formed sequences, then the nearest ill-formed ones.
  for (const std::string_view good :
       {"\xc2\x80"sv, "\xdf\xbf"sv, "\xe0\xa0\x80"sv, "\xe0\xbf\xbf"sv, "\xe1\x80\x80"sv,
        "\xec\xbf\xbf"sv, "\xed\x80\x80"sv, "\xed\x9f\xbf"sv, "\xee\x80\x80"sv, "\xef\xbf\xbf"sv,
        "\xf0\x90\x80\x80"sv, "\xf0\xbf\xbf\xbf"sv, "\xf1\x80\x80\x80"sv, "\xf3\xbf\xbf\xbf"sv,
        "\xf4\x80\x80\x80"sv, "\xf4\x8f\xbf\xbf"sv, "\x7f"sv}) {
    const std::string text = "\"" + std::string(good) + "\"";
    reader r(text);
    CHECK(r.next() == token::string);
    CHECK_EQ(r.text(), good);
  }
  for (const std::string_view bad :
       {"\x80"sv, "\xbf"sv, "\xc0\x80"sv, "\xc1\xbf"sv, "\xc2\x7f"sv, "\xc2\xc0"sv,
        "\xe0\x9f\xbf"sv, "\xe0\xa0\x7f"sv, "\xed\xa0\x80"sv, "\xed\xbf\xbf"sv, "\xe1\x80\xc0"sv,
        "\xf0\x8f\xbf\xbf"sv, "\xf0\x90\x80\xc0"sv, "\xf4\x90\x80\x80"sv, "\xf5\x80\x80\x80"sv,
        "\xff"sv, "\xe1\x80"sv, "\xf1\x80\x80"sv}) {
    const std::string text = "\"" + std::string(bad) + "\"";
    reader r(text);
    CHECK(r.next() == token::error);
    CHECK(r.failure() == error::invalid_utf8);
  }
}

TEST_CASE("json reader: a close that does not match its open is refused") {
  for (const std::string_view text : {"[1}"sv, R"({"a":1])"sv, "[{}}"sv, R"({"a":[]})"sv}) {
    reader r(text);
    token t = r.next();
    while (t != token::end && t != token::error)
      t = r.next();
    if (text == R"({"a":[]})"sv) {
      CHECK(t == token::end); // the control: matched closes
      continue;
    }
    CHECK(t == token::error);
    CHECK(r.failure() == error::unexpected_character);
  }
}

TEST_CASE("json reader: a string without escapes is borrowed, one with escapes decoded") {
  // \x5c is the backslash: escapes written as JSON text, not decoded by C++.
  const std::string text = "[\"plain\",\"tab\\there\",\"\x5cu00e9\x5cud83d\x5cude00\\/\"]";
  reader r(text);
  char buf[32];
  CHECK(r.next() == token::begin_array);
  CHECK(r.next() == token::string);
  CHECK(!r.escaped());
  const auto plain = r.string_value(buf);
  REQUIRE(plain.has_value());
  CHECK_EQ(*plain, "plain"sv);
  CHECK(plain->data() == text.data() + 2); // the input itself, no copy
  CHECK(r.next() == token::string);
  CHECK(r.escaped());
  const auto tab = r.string_value(buf);
  REQUIRE(tab.has_value());
  CHECK_EQ(*tab, "tab\there"sv);
  CHECK(tab->data() == buf);
  CHECK(r.next() == token::string);
  const auto wide = r.string_value(buf);
  REQUIRE(wide.has_value());
  CHECK_EQ(*wide, "\xc3\xa9\xf0\x9f\x98\x80/"sv); // U+00E9, U+1F600 from a pair, '/'
}

TEST_CASE("json reader: decoding into a buffer too small is overflow; raw size always fits") {
  reader r(R"("a\nbcd")");
  CHECK(r.next() == token::string);
  char small[4];
  CHECK(r.string_value(small).error() == error::overflow);
  std::vector<char> exact(r.text().size());
  CHECK(r.string_value(exact).has_value());
  char tiny[2];
  // \x5c is the backslash: escapes written as JSON text, not decoded by C++.
  CHECK(unescape("\x5cu00e9", tiny).has_value());
  CHECK(unescape("x\x5cu00e9", tiny).error() == error::overflow);
  char four[4];
  CHECK(unescape("\x5cud83d\x5cude00", four).has_value());
  char three[3];
  CHECK(unescape("\x5cud83d\x5cude00", three).error() == error::overflow);
  // A decoded escape that does not fit after what is already written: the span is a
  // prefix of a larger array, so a wrong bound writes in bounds and is seen as success.
  char room[8] = {};
  CHECK(unescape("\x5cu00e9", std::span<char>(room, 2)).has_value());
  const auto two = unescape("xy\x5cu00e9", std::span<char>(room, 3));
  REQUIRE(!two.has_value());
  CHECK(two.error() == error::overflow);
  const auto pair = unescape("x\x5cud83d\x5cude00", std::span<char>(room, 4));
  REQUIRE(!pair.has_value());
  CHECK(pair.error() == error::overflow);
}

TEST_CASE("json reader: unescape and raw_equals refuse bad escapes in text not from the reader") {
  char buf[16];
  CHECK(unescape(R"(\q)", buf).error() == error::invalid_escape);
  CHECK(unescape(R"(\ud800x)", buf).error() == error::unpaired_surrogate);
  CHECK(unescape(R"(\ud800)", buf).error() == error::unexpected_end); // the pair may follow
  CHECK(unescape(R"(\u12)", buf).error() == error::unexpected_end);
  CHECK(unescape("\\", buf).error() == error::unexpected_end);
  CHECK(!raw_equals(R"(\q)", "q"));
}

TEST_CASE("json reader: raw_equals compares a raw member name with a decoded one") {
  CHECK(raw_equals("id", "id"));
  // \x5c is the backslash: escapes written as JSON text, not decoded by C++.
  CHECK(raw_equals("\x5cu0069d", "id"));
  CHECK(raw_equals(R"(a\"b)", "a\"b"));
  CHECK(raw_equals("\x5cud83d\x5cude00", "\xf0\x9f\x98\x80"));
  CHECK(raw_equals("", ""));
  CHECK(!raw_equals("id", "i"));
  CHECK(!raw_equals("i", "id"));
  CHECK(!raw_equals("\x5cu0069", "j"));
  CHECK(!raw_equals("\x5cu00e9", "\xc3"));      // decoded is a prefix of the escape's bytes
  CHECK(!raw_equals("\x5cu00e9", "\xc3\xa9x")); // decoded is longer
}

TEST_CASE("json reader: skip passes over a member's value or a whole container") {
  reader r(R"({"skip":{"a":[1,{"b":[]}],"c":"}"},"n":[[],[[]]],"s":5,"keep":true})");
  CHECK(r.next() == token::begin_object);
  CHECK(r.next() == token::key);
  CHECK(r.skip() == token::end_object); // the whole object value
  CHECK_EQ(r.depth(), std::size_t{1});
  CHECK(r.next() == token::key);
  CHECK(r.next() == token::begin_array);
  CHECK(r.skip() == token::end_array); // from its begin
  CHECK_EQ(r.depth(), std::size_t{1});
  CHECK(r.next() == token::key);
  CHECK(r.skip() == token::number); // a scalar value
  CHECK(r.next() == token::key);
  CHECK_EQ(r.text(), "keep"sv);
  CHECK(r.next() == token::literal_true);
  CHECK(r.skip() == token::literal_true); // nothing to skip after a scalar
  CHECK(r.next() == token::end_object);
  CHECK(r.next() == token::end);
  reader bad(R"({"x":[1,2,)");
  CHECK(bad.next() == token::begin_object);
  CHECK(bad.next() == token::key);
  CHECK(bad.skip() == token::error);
  CHECK(bad.failure() == error::unexpected_end);
}

TEST_CASE("json reader: nesting up to max_depth is read; one more level is too_deep") {
  using shallow = basic_reader<reader_options{.max_depth = 3}>;
  shallow ok("[[{}]]");
  token t = token::end;
  do
    t = ok.next();
  while (t != token::end && t != token::error);
  CHECK(t == token::end);
  shallow deep("[[[[]]]]");
  CHECK(deep.next() == token::begin_array);
  CHECK(deep.next() == token::begin_array);
  CHECK(deep.next() == token::begin_array);
  CHECK_EQ(deep.depth(), std::size_t{3});
  CHECK(deep.next() == token::error);
  CHECK(deep.failure() == error::too_deep);
  CHECK_EQ(deep.offset(), std::size_t{3});
  // Depth past 64 crosses into the second word of the level bits.
  using wide = basic_reader<reader_options{.max_depth = 130}>;
  std::string mixed;
  for (int i = 0; i < 130; ++i)
    mixed += i % 3 == 0 ? R"({"k":)" : "[";
  mixed += "0";
  for (int i = 129; i >= 0; --i)
    mixed += i % 3 == 0 ? "}" : "]";
  wide w(mixed);
  do
    t = w.next();
  while (t != token::end && t != token::error);
  CHECK(t == token::end);
}

TEST_CASE("json reader: path names each value by member names and indices") {
  path_reader r(R"({"items":[{"id":1},{"id":2,"tags":["a"]}],"x~/y":null})");
  std::vector<std::string> seen;
  for (token t = r.next(); t != token::end && t != token::error; t = r.next())
    seen.push_back(pointer_of(r));
  const std::vector<std::string> expected = {
      "",                // {
      "/items",          // key items
      "/items",          // [
      "/items/0",        // {
      "/items/0/id",     // key id
      "/items/0/id",     // 1
      "/items/0",        // }
      "/items/1",        // {
      "/items/1/id",     // key
      "/items/1/id",     // 2
      "/items/1/tags",   // key
      "/items/1/tags",   // [
      "/items/1/tags/0", // "a"
      "/items/1/tags",   // ]
      "/items/1",        // }
      "/items",          // ]
      "/x~0~1y",         // key, escaped per RFC 6901
      "/x~0~1y",         // null
      "",                // }
  };
  CHECK_EQ(seen.size(), expected.size());
  for (std::size_t i = 0; i < seen.size() && i < expected.size(); ++i)
    CHECK_EQ(seen[i], expected[i]);
}

TEST_CASE("json reader: after an error the path names the value being read") {
  path_reader r(R"({"a":[0,{"b":"\x"}]})");
  token t = r.next();
  while (t != token::error && t != token::end)
    t = r.next();
  CHECK(t == token::error);
  CHECK_EQ(pointer_of(r), "/a/1/b");
  path_reader key(R"({"a":1,"\x":2})");
  do
    t = key.next();
  while (t != token::error && t != token::end);
  CHECK_EQ(pointer_of(key), ""); // a bad member name: its object, not the previous member
  path_reader array("[1,2,tru]");
  do
    t = array.next();
  while (t != token::error && t != token::end);
  CHECK_EQ(pointer_of(array), "/2");
}

TEST_CASE("json reader: an error where a container's comma or close is due names the "
          "container") {
  const auto pointer_after_error = [](std::string_view text) {
    path_reader r(text);
    token t = r.next();
    while (t != token::error && t != token::end)
      t = r.next();
    CHECK(t == token::error);
    return pointer_of(r);
  };
  // Views into longer buffers whose next byte would close what the view leaves open.
  constexpr std::string_view object = R"({"a":{"b":1}})";
  CHECK_EQ(pointer_after_error(object.substr(0, 11)), "/a"); // {"a":{"b":1
  CHECK_EQ(pointer_after_error(object.substr(0, 12)), "");   // {"a":{"b":1}
  constexpr std::string_view array = "[[7,8]]";
  CHECK_EQ(pointer_after_error(array.substr(0, 5)), "/0"); // [[7,8
  CHECK_EQ(pointer_after_error(array.substr(0, 6)), "");   // [[7,8]
  // A wrong byte there, not the end: the same.
  CHECK_EQ(pointer_after_error(R"({"a":1 "b":2})"), "");
  CHECK_EQ(pointer_after_error("[1}"), "");
}

TEST_CASE("json reader: a pointer decodes escaped member names and refuses a small buffer") {
  path_reader r(R"({"A\/b":{"":[7]}})");
  token t = r.next();
  while (t != token::number)
    t = r.next();
  CHECK_EQ(pointer_of(r), "/A~1b//0");
  char small[5];
  CHECK(format_pointer(r.path(), small).error() == error::overflow);
  char exact[8];
  CHECK(format_pointer(r.path(), exact).has_value());
  char none[1];
  CHECK_EQ(*format_pointer({}, std::span<char>(none, 0)), ""sv);
}

TEST_CASE("json reader: without track_path the reader carries no path storage") {
  CHECK(sizeof(reader) < sizeof(path_reader));
  CHECK(sizeof(reader) <= 96); // pointers, the token's view, depth, 64 bits of kinds, flags
  CHECK(sizeof(path_reader) >= 64 * sizeof(path_element));
}

// Each text is a view into a longer buffer whose next bytes would complete what the text
// cuts off: a reader that looks past the end of its text reads them.
TEST_CASE("json reader: an escape or UTF-8 sequence cut off by the end of the text is refused") {
  const auto failure_of = [](std::string_view text) {
    reader r(text);
    while (r.next() != token::error && r.current() != token::end) {
    }
    return r.failure();
  };
  // \x5c is the backslash: escapes written as JSON text, not decoded by C++.
  const std::string_view surrogate_then_backslash = "\"\x5cud800\x5cx\"";
  CHECK(failure_of(surrogate_then_backslash.substr(0, 8)) == error::unexpected_end);
  const std::string_view short_hex = "\"\x5cu1234\"";
  CHECK(failure_of(short_hex.substr(0, 5)) == error::unexpected_end);
  const std::string_view euro = "\"\xe2\x82\xac\"";
  CHECK(failure_of(euro.substr(0, 3)) == error::invalid_utf8);
}

// Every prefix of each number, in each place inside an array or object. The view ends inside
// a longer buffer, whose next bytes go on with the number.
TEST_CASE("json reader: a number that the end of the text may have cut off is not handed out") {
  struct place {
    std::string_view before, after;
    std::size_t numbers; // whole numbers in `before`
  };
  constexpr place places[] = {
      {"[", "]", 0}, {"[7,", "]", 1}, {R"({"t":)", "}", 0}, {R"({"a":[{"t":)", "}]}", 0}};
  for (const place& at : places)
    for (const std::string_view number : {"0", "-0", "12", "-3.5", "1e5", "1E+10", "-0.25e-3"}) {
      const std::string text = std::string(at.before) + std::string(number) + std::string(at.after);
      for (std::size_t length = 1; length <= number.size(); ++length) {
        reader r(std::string_view(text).substr(0, at.before.size() + length));
        std::size_t numbers = 0;
        while (r.next() != token::error && r.current() != token::end)
          numbers += r.current() == token::number;
        CHECK_EQ(numbers, at.numbers);
        CHECK(r.current() == token::error);
        const bool whole = detail::scan_number(number.substr(0, length)).end == length;
        CHECK(r.failure() == (whole ? error::unexpected_end : error::invalid_number));
        CHECK_EQ(r.offset(), at.before.size() + (whole ? length : 0));
      }
      // One byte after the number, a space too, and it is whole.
      for (const std::string_view next : {at.after.substr(0, 1), " "sv}) {
        const std::string more = std::string(at.before) + std::string(number) + std::string(next);
        reader r(more);
        std::string_view last;
        while (r.next() != token::error && r.current() != token::end)
          if (r.current() == token::number)
            last = r.text();
        CHECK_EQ(last, number);
      }
    }
}

TEST_CASE("json reader: a number that is the whole text ends where the text ends") {
  CHECK_EQ(tokens_of("-3.5"sv.substr(0, 2)), "N(-3)$");
  CHECK_EQ(tokens_of("-3.5"), "N(-3.5)$");
  CHECK_EQ(tokens_of(" 12"), "N(12)$");
}

TEST_CASE("json reader: before the first next() there is no token and no failure") {
  reader r("[1]");
  CHECK(r.current() == token::none);
  CHECK(!r.failure().has_value());
  CHECK_EQ(r.offset(), std::size_t{0});
  CHECK(r.skip() == token::none); // reads nothing
  CHECK(r.next() == token::begin_array);
  CHECK_EQ(r.offset(), std::size_t{0});
}
