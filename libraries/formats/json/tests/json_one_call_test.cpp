// A text read and written in one call (read.hpp, text.hpp), a value deep in it, a list one
// element at a time, and the calls on the reader below them (reader.hpp's find, more and
// refuse, bind.hpp's read_next; decision 0255 items 2 and 5 to 10).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/testing/testing.hpp>

namespace json = vtr::json;
using json::error;
using namespace std::literals;

namespace {

struct hour {
  std::string at;
  double temperature = 0;
  static constexpr auto json = json::members();
};

struct note {
  std::string_view text;
  static constexpr auto json = json::members();
};

struct part {
  std::vector<int> list = {5};
  static constexpr auto json = json::members(json::or_default(&part::list));
};

struct everything {
  std::vector<hour> hours;
  std::vector<int> none;
  json::bounded<char, 8> name;
  std::optional<int> absent;
  static constexpr auto json = json::members();
};

struct empty {
  static constexpr auto json = json::fields();
};

struct at_most_two {
  std::span<const int> list;
  static constexpr auto json = json::members(json::at_most(2, &at_most_two::list));
};

struct step {
  int number = 0;
  static constexpr auto json = json::fields("n", &step::number);
};

// The text at exactly its size on the heap, so that ASan sees a read past its end.
struct copied {
  explicit copied(std::string_view text)
      : size(text.size()), bytes(new char[size == 0 ? 1 : size]) {
    std::memcpy(bytes.get(), text.data(), size);
  }
  [[nodiscard]] std::string_view view() const { return {bytes.get(), size}; }
  std::size_t size;
  std::unique_ptr<char[]> bytes;
};

// A store with no room at all, and one with room for one short piece at a time.
struct no_store {
  void* allocate(std::size_t, std::size_t) noexcept { return nullptr; }
};
struct one_piece {
  void* allocate(std::size_t n, std::size_t) noexcept { return n <= sizeof(room) ? room : nullptr; }
  char room[64];
};

// "code line:column pointer" of a refusal, or "good".
template <class T>
std::string said(const std::expected<T, json::mistake>& got) {
  if (got.has_value())
    return "good";
  const json::mistake& why = got.error();
  return std::string(json::describe(why.code)) + " " + std::to_string(why.line) + ":" +
         std::to_string(why.column) + " " + why.pointer;
}

template <class T>
std::string at(std::string_view text, std::string_view pointer) {
  const copied copy(text);
  const auto got = json::read_at<T>(copy.view(), pointer);
  if (got.has_value())
    return "= " + json::to_text(*got);
  return said(got);
}

// The rounds of a loop over a list: the elements, then what was said of a mistake.
std::string rounds(std::string_view text, std::string_view pointer = "") {
  const copied copy(text);
  std::string all;
  for (const auto& next : json::each<int>(copy.view(), pointer))
    all += (next.has_value() ? std::to_string(*next) : said(next)) + ";";
  return all;
}

} // namespace

TEST_CASE("json-one-call: place_of counts lines and characters from 1") {
  constexpr std::string_view text = "a\n\xc3\xbc\xe2\x82\xac{\r\n\nz";
  CHECK((json::place_of(text, 0) == json::place{1, 1}));
  CHECK((json::place_of(text, 1) == json::place{1, 2}));
  CHECK((json::place_of(text, 2) == json::place{2, 1}));
  CHECK((json::place_of(text, 4) == json::place{2, 2}));
  CHECK((json::place_of(text, 7) == json::place{2, 3}));
  CHECK((json::place_of(text, 10) == json::place{3, 1}));
  CHECK((json::place_of(text, 11) == json::place{4, 1}));
  CHECK((json::place_of(text, 1000) == json::place{4, 2})); // the text's end
}

TEST_CASE("json-one-call: a mistake owns what it says") {
  std::expected<hour, json::mistake> got = std::unexpected(json::mistake());
  {
    const copied text("{\"at\":\"x\",\n \"temperature\":\"warm\"}");
    got = json::read<hour>(text.view());
  }
  CHECK_EQ(said(got), "value of the wrong type 2:16 /temperature");
  CHECK_EQ(got.error().offset, 26u);
  CHECK_EQ(said(json::read<hour>("")), "unexpected end of text 1:1 ");
  CHECK_EQ(said(json::read<hour>("{\"at\":\"\",\"temperature\":1} 2")),
           "content after the value 1:27 ");
}

TEST_CASE("json-one-call: explain shows the place, and nothing that a terminal obeys") {
  const auto explained = [](std::string_view text) {
    const auto got = json::read<std::vector<hour>>(text);
    REQUIRE(!got.has_value());
    return json::explain(text, got.error());
  };
  CHECK_EQ(explained("[\n\t{\"at\": 5}\r\n]"),
           "2:9: value of the wrong type (/0/at)\n   {\"at\": 5}\n          ^");
  CHECK_EQ(explained("[\n"),
           "2:1: unexpected end of text (/0)"); // an empty line has nothing to show
  CHECK_EQ(explained("{}"), "1:1: value of the wrong type\n  {}\n  ^");
  // An escape sequence, DEL, a C1 control, a direction mark, a line separator, a space of no
  // width, a direction's isolate, a byte that is no UTF-8; the letter behind them is shown.
  CHECK_EQ(explained("[ \x1b[31m\x7f\xc2\x9b\xe2\x80\xae\xe2\x80\xa8\xe2\x80\x8b\xe2\x81\xa6\xff"
                     "\xc3\xbc"),
           "1:3: unexpected character (/0)\n  [ ?[31m???????\xc3\xbc\n    ^");
}

TEST_CASE("json-one-call: explain cleans the member's name too, and cuts a long line") {
  const auto shown = [](std::string_view text) {
    const auto got = json::read<std::map<std::string, int>>(text);
    REQUIRE(!got.has_value());
    return json::explain(text, got.error());
  };
  CHECK_EQ(shown("{\"\x5cu001b[2J\":true}"),
           "1:14: value of the wrong type (/?[2J)\n  {\"\x5cu001b[2J\":true}\n               ^");
  const std::string text =
      "{\"" + std::string(100, 'n') + "\":true, \"" + std::string(200, 'z') + "\":1}";
  CHECK_EQ(shown(text), "1:105: value of the wrong type (/" + std::string(71, 'n') + "...)\n  " +
                            text.substr(104 - 48, 72) + "\n  " + std::string(48, ' ') + "^");
}

TEST_CASE("json-one-call: a refusal of read with a store explains itself the same way") {
  one_piece store;
  no_store full;
  constexpr std::string_view text = R"({"text":1})";
  const auto got = json::read<note>(text, store);
  REQUIRE(!got.has_value());
  CHECK_EQ(json::explain(text, json::mistake(text, got.error())),
           "1:9: value of the wrong type (/text)\n  {\"text\":1}\n          ^");
  const auto none = json::read<note>("{\"text\":\"\x5cn\"}", full);
  REQUIRE(!none.has_value());
  CHECK_EQ(json::describe(none.error()), "no memory left for the value"sv);
  CHECK_EQ(json::describe(got.error()), "value of the wrong type"sv);
}

TEST_CASE("json-one-call: read_at follows a JSON Pointer") {
  constexpr std::string_view text =
      R"({"foo":["bar",{"baz":7}],"":0,"a/b":1,"m~n":8,"q\"r":[[1,2],3],"now":{"t":-3.5}})";
  CHECK_EQ(at<double>(text, "/now/t"), "= -3.5");
  CHECK_EQ(at<std::string>(text, "/foo/0"), "= \"bar\"");
  CHECK_EQ(at<int>(text, "/foo/1/baz"), "= 7");
  CHECK_EQ(at<int>(text, "/"), "= 0");
  CHECK_EQ(at<int>(text, "/a~1b"), "= 1");
  CHECK_EQ(at<int>(text, "/m~0n"), "= 8");
  CHECK_EQ(at<int>(R"({"~1":3,"/":4})", "/~01"), "= 3");
  CHECK_EQ(at<std::vector<int>>(text, "/q\"r/0"), "= [1,2]");
  CHECK_EQ(at<std::vector<int>>("[4,5]", ""), "= [4,5]");
  CHECK_EQ(at<int>("[4,5]", "/1"), "= 5");
}

TEST_CASE("json-one-call: read_at says what is not there, and where it would be") {
  constexpr std::string_view text = R"({"a":{"b":[1,2]},"c":true})";
  CHECK_EQ(at<int>(text, "/x"), "required member missing 1:1 /x");
  CHECK_EQ(at<int>(text, "/a/x"), "required member missing 1:6 /a/x");
  CHECK_EQ(at<int>(text, "/a/b/2"), "required member missing 1:11 /a/b/2");
  CHECK_EQ(at<int>(text, "/a/b/-"), "required member missing 1:11 /a/b/-");
  CHECK_EQ(at<int>(text, "/a/b/01"), "required member missing 1:11 /a/b/01");
  // 2^64 + 1 is not 1.
  CHECK_EQ(at<int>(text, "/a/b/18446744073709551617"),
           "required member missing 1:11 /a/b/18446744073709551617");
  CHECK_EQ(at<int>(text, "/a/b/"), "required member missing 1:11 /a/b/");
  CHECK_EQ(at<int>(text, "/c/x"), "required member missing 1:22 /c/x");
  // No pointer at all: nothing is at it.
  CHECK_EQ(at<int>(text, "a"), "required member missing 1:1 a");
  CHECK_EQ(at<int>(text, "/a~"), "required member missing 1:1 /a~");
  CHECK_EQ(at<int>(text, "/a~2"), "required member missing 1:1 /a~2");
  CHECK_EQ(at<int>(text, "/a/b"), "value of the wrong type 1:11 /a/b");
}

TEST_CASE("json-one-call: read_at checks the whole text, before the value and behind it") {
  CHECK_EQ(at<int>(R"({"a":1,"b":})", "/a"), "unexpected character 1:12 /b");
  CHECK_EQ(at<int>(R"({"a":1)", "/a"), "unexpected end of text 1:7 ");
  CHECK_EQ(at<int>(R"({"a":1}})", "/a"), "content after the value 1:8 ");
  CHECK_EQ(at<int>(R"({"b":[1,],"a":1})", "/a"), "unexpected character 1:9 /b/1");
  CHECK_EQ(at<int>(R"({"b":[1,]})", "/a"), "unexpected character 1:9 /b/1");
  CHECK_EQ(at<int>(R"({"b":1} x)", "/a"), "content after the value 1:9 ");
  CHECK_EQ(at<int>(R"({"b":1} x)", "a"), "content after the value 1:9 ");
  CHECK_EQ(at<int>("", "/a"), "unexpected end of text 1:1 ");
}

TEST_CASE("json-one-call: read_at refuses a name on its way that is there twice, and no other") {
  CHECK_EQ(at<int>(R"({"a":1,"a":2})", "/a"), "member named twice 1:8 /a");
  CHECK_EQ(at<int>("{\"a\":1,\"\x5cu0061\":2}", "/a"), "member named twice 1:8 /a");
  CHECK_EQ(at<int>(R"({"a":{"b":1},"c":{"a":0},"a":{}})", "/a/b"), "member named twice 1:26 /a");
  CHECK_EQ(at<int>(R"([{"a":1,"b":[{"a":2}],"a":3},{"0":1}])", "/0/a"),
           "member named twice 1:23 /0/a");
  CHECK_EQ(at<int>(R"({"a":{},"a":{"b":1}})", "/a/b"), "member named twice 1:9 /a");
  // The same names elsewhere are others.
  CHECK_EQ(at<int>(R"({"a":{"b":1,"a":2},"b":3,"c":4,"c":5})", "/a/b"), "= 1");
}

TEST_CASE("json-one-call: read_at goes down 64 levels") {
  const auto nested = [](std::size_t levels) {
    std::string text;
    std::string pointer;
    for (std::size_t i = 0; i < levels; ++i) {
      text += '[';
      pointer += "/0";
    }
    text += '5';
    text.append(levels, ']');
    return at<int>(text, pointer);
  };
  CHECK_EQ(nested(64), "= 5");
  CHECK(nested(200).starts_with("nesting too deep"));
}

TEST_CASE("json-one-call: each gives every element, then ends") {
  CHECK_EQ(rounds("[1,2,3]"), "1;2;3;");
  CHECK_EQ(rounds("[]"), "");
  CHECK_EQ(rounds(R"({"x":[9],"list":[1,2],"y":{"list":[]}})", "/list"), "1;2;");
  std::string text = "[0";
  for (int i = 1; i < 20'000; ++i)
    text += "," + std::to_string(i);
  text += ']';
  int expected = 0;
  for (const auto& next : json::each<int>(text)) {
    REQUIRE(next.has_value());
    REQUIRE(*next == expected);
    ++expected;
  }
  CHECK_EQ(expected, 20'000);
}

TEST_CASE("json-one-call: an element of each has nothing of the one before") {
  std::size_t sizes = 0;
  for (const auto& next : json::each<part>(R"([{"list":[1,2]},{}])"))
    sizes = sizes * 10 + next->list.size();
  CHECK_EQ(sizes, 21u);
}

TEST_CASE("json-one-call: a mistake is each's last round, wherever it is") {
  CHECK_EQ(rounds("[1,true,3]"), "1;value of the wrong type 1:4 /1;");
  CHECK_EQ(rounds("[1,2"), "1;unexpected end of text 1:5 ;");
  CHECK_EQ(rounds("[1 2]"), "1;unexpected character 1:4 ;");
  CHECK_EQ(rounds("[1] x"), "1;content after the value 1:5 ;");
  CHECK_EQ(rounds(R"({"a":[1],"b":})", "/a"), "1;unexpected character 1:14 /b;");
  CHECK_EQ(rounds(R"({"a":[1],"a":[2]})", "/a"), "1;member named twice 1:10 /a;");
  CHECK_EQ(rounds(R"({"b":[1]})", "/a"), "required member missing 1:1 /a;");
  CHECK_EQ(rounds(R"({"a":{}})", "/a"), "value of the wrong type 1:6 /a;");
  CHECK_EQ(rounds(""), "unexpected end of text 1:1 ;");
}

TEST_CASE("json-one-call: to_text writes what read reads, on one line or on many") {
  const everything value{
      .hours = {{"09:00", -4}, {"12:00", 2.5}}, .none = {}, .name = "n\"", .absent = {}};
  CHECK_EQ(json::to_text(value),
           R"({"hours":[{"at":"09:00","temperature":-4},{"at":"12:00","temperature":2.5}],)"
           R"("none":[],"name":"n\""})");
  // What `JSON.stringify(value, null, 2)` gives for it.
  CHECK_EQ(json::to_text(value, json::indented), R"({
  "hours": [
    {
      "at": "09:00",
      "temperature": -4
    },
    {
      "at": "12:00",
      "temperature": 2.5
    }
  ],
  "none": [],
  "name": "n\""
})");
  CHECK_EQ(json::to_text(empty{}, json::indented), "{}");
  CHECK_EQ(json::to_text(5, json::indented), "5");
  const auto again = json::read<everything>(json::to_text(value, json::indented));
  REQUIRE(again.has_value());
  CHECK_EQ(again->hours[1].at, "12:00");
}

TEST_CASE("json-one-call: the indent is a number of spaces for each level") {
  char room[64];
  json::basic_writer<json::buffer_sink, json::writer_options{.max_depth = 2, .indent = 3}> w{
      json::buffer_sink{room}};
  w.begin_array();
  w.begin_array();
  w.value(1);
  w.value(2);
  w.end_array();
  w.end_array();
  CHECK_EQ(w.out().view(), "[\n   [\n      1,\n      2\n   ]\n]"sv);
  CHECK((json::writer_options{.indent = 10}.valid()));
  CHECK(!(json::writer_options{.indent = 11}.valid()));
}

TEST_CASE("json-one-call: to_text throws for a value that has no JSON") {
  const auto thrown = [](const auto& value) {
    using V = std::remove_cvref_t<decltype(value)>;
    std::string (*volatile write)(const V&) = json::to_text<V>;
    try {
      (void)write(value);
    } catch (const vtr::invalid_argument& e) {
      return e.is(error::not_finite) ? "not finite"sv : "another code"sv;
    } catch (const vtr::malformed_data& e) {
      return e.is(error::invalid_utf8) ? "no UTF-8"sv : "another code"sv;
    }
    return "nothing"sv;
  };
  CHECK_EQ(thrown(std::numeric_limits<double>::quiet_NaN()), "not finite"sv);
  CHECK_EQ(thrown(std::numeric_limits<float>::infinity()), "not finite"sv);
  CHECK_EQ(thrown("\xff"s), "no UTF-8"sv);
  CHECK_EQ(thrown("good"s), "nothing"sv);
}

TEST_CASE("json-one-call: find, more and read_next walk a text without a heap") {
  no_store none;
  constexpr std::string_view text =
      R"({"now":{"sky":["{"],"t":-3.5},"hours":[ {"n":1} , {"n":2,"x":[]} ],"end":"no"})";
  json::reader in(text);
  REQUIRE(in.find("now"));
  CHECK(in.current() == json::token::key);
  REQUIRE(in.find("t"));
  CHECK_EQ(json::read_next<double>(in, none).value_or(0), -3.5);
  CHECK(!in.more());
  CHECK(in.next() == json::token::end_object);

  json::reader list(text);
  REQUIRE(list.find("hours"));
  REQUIRE(list.next() == json::token::begin_array);
  int sum = 0;
  while (list.more()) {
    const auto got = json::read_next<step>(list, none);
    REQUIRE(got.has_value());
    sum = sum * 10 + got->number;
  }
  CHECK_EQ(sum, 12);
  CHECK(!list.failure().has_value());
  CHECK(list.next() == json::token::end_array);
}

TEST_CASE("json-one-call: find says no at an object without the name, no object, and an error") {
  json::reader absent(R"({"a":{"b":1},"c":2} )");
  CHECK(!absent.find("b"));
  CHECK(absent.current() == json::token::end_object);
  CHECK(!absent.failure().has_value());
  json::reader list("[1]");
  CHECK(!list.find("a"));
  CHECK(list.current() == json::token::begin_array);
  json::reader broken(R"({"a":tru,"b":1})");
  CHECK(!broken.find("b"));
  CHECK(broken.failure() == error::unexpected_character);
  json::reader escaped("{\"\x5cu0062\":1}");
  CHECK(escaped.find("b"));
}

TEST_CASE("json-one-call: a loop on more() ends, whatever the text") {
  no_store none;
  for (const std::string_view text :
       {"[1,2", "[1,", "[", "[1 2]", "[1}", "[1,true]", "[1,2]", "[]", "[ ]", "[1,[]]"}) {
    const copied copy(text);
    json::reader in(copy.view());
    (void)in.next();
    int turns = 0;
    std::size_t refused_at = 0;
    while (in.more()) {
      REQUIRE(++turns < 10);
      if (const auto got = json::read_next<int>(in, none); !got) {
        refused_at = got.error().offset;
        CHECK(got.error().pointer_lost); // this reader keeps no path
      }
    }
    const bool good = text == "[1,2]" || text == "[]" || text == "[ ]";
    CHECK_EQ(in.failure().has_value(), !good);
    if (!good)
      CHECK_EQ(refused_at, in.offset());
  }
  json::reader top("5");
  CHECK(top.more()); // the one value
  (void)top.next();
  CHECK(!top.more());
}

TEST_CASE("json-one-call: read_next names the member when the reader keeps its path") {
  one_piece store;
  json::basic_reader<json::reader_options{.max_depth = 8, .track_path = true}> in(
      R"({"hours":[{"at":"","temperature":1},{"at":"","temperature":true}]})");
  REQUIRE(in.find("hours"));
  (void)in.next();
  CHECK(json::read_next<hour>(in, store).has_value());
  const auto got = json::read_next<hour>(in, store);
  REQUIRE(!got.has_value());
  CHECK_EQ(got.error().pointer, "/hours/1/temperature"sv);
  CHECK_EQ(got.error().offset, 59u);
  CHECK(!in.more());
  CHECK(in.failure() == error::wrong_type);
  in.refuse(error::too_long); // the first reason stays
  CHECK(in.failure() == error::wrong_type);
}

namespace {
struct bump {
  std::span<std::byte> room;
  std::size_t used = 0;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    const std::size_t at = (used + align - 1) / align * align;
    if (at > room.size() || room.size() - at < n)
      return nullptr;
    used = at + n;
    return room.data() + at;
  }
};
struct line {
  std::string_view name;
  std::span<const int> counts;
  static constexpr auto json = json::members();
};
struct order {
  std::span<const line> lines;
  static constexpr auto json = json::members();
};
} // namespace

TEST_CASE("json-one-call: a list in the store has its elements there, and no more") {
  alignas(8) std::byte bytes[256];
  const copied text("{\"lines\":[{\"name\":\"a,]\",\"counts\":[1,2]},{\"name\":\"\x5cn\","
                    "\"counts\":[]}]}");
  bump store{bytes};
  const auto got = json::read<order>(text.view(), store);
  REQUIRE(got.has_value());
  REQUIRE(got->lines.size() == 2);
  CHECK_EQ(got->lines[0].name, "a,]"sv);
  REQUIRE(got->lines[0].counts.size() == 2);
  CHECK_EQ(got->lines[0].counts[1], 2);
  CHECK_EQ(got->lines[1].name, "\n"sv);
  CHECK(got->lines[1].counts.empty());
  CHECK_EQ(store.used, 2 * sizeof(line) + 2 * sizeof(int) + 2); // "\n" as the text has it
  CHECK_EQ(json::to_text(*got), text.view());
  CHECK(!json::owning<order>);
}

TEST_CASE("json-one-call: a list in the store is refused when the store is full, and for "
          "what is wrong in it") {
  alignas(8) std::byte bytes[256];
  const copied text(R"({"lines":[{"name":"a","counts":[]},{"name":"b","counts":[]}]})");
  bump small{std::span(bytes).first(sizeof(line))};
  const auto refused = json::read<order>(text.view(), small);
  REQUIRE(!refused.has_value());
  CHECK(refused.error().code == error::overflow);
  CHECK_EQ(refused.error().offset, 10u);
  // An element with fewer bytes than any that is one.
  bump again{bytes};
  const auto wrong = json::read<order>("{\"lines\":[1]}", again);
  REQUIRE(!wrong.has_value());
  CHECK(wrong.error().code == error::wrong_type);
  CHECK_EQ(wrong.error().pointer, "/lines/0"sv);
  // at_most holds before the store is full.
  bump third{bytes};
  const auto two = json::read<at_most_two>("{\"list\":[1,2]}", third);
  REQUIRE(two.has_value());
  CHECK_EQ(two->list.size(), 2u);
  const auto three = json::read<at_most_two>("{\"list\":[1,2,3]}", third);
  REQUIRE(!three.has_value());
  CHECK(three.error().code == error::too_long);
}
