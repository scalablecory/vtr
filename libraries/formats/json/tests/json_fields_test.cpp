// Described types (fields.hpp) read and written (bind.hpp): every member type, nesting,
// arrays, optionals, escapes and surrogate pairs, numbers that round-trip, and each
// refusal with its code and JSON Pointer.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/json/bind.hpp>
#include <vtr/testing/testing.hpp>

// Functions at namespace scope named like locals of json::read's walk: GCC 14.2 crashed
// instantiating `binder::object` in such a program while it sized an array with a local
// constant of the same name (research/gcc14-ice-shadowed-constant.md). Every read below
// instantiates it with these visible; the case "a program with functions named like the
// walk's locals reads" names the check.
int count(int& out);
int desc(int& out);
int seen(int& out);

namespace json = vtr::json;
using json::error;
using namespace std::literals;

namespace {

struct point {
  std::int32_t across = 0;
  std::int32_t down = 0;
  static constexpr auto json = json::fields("x", &point::across, "y", &point::down);
  friend bool operator==(const point&, const point&) = default;
};

struct shape {
  json::bounded<char, 16> name;
  std::optional<std::string_view> note;
  point origin;
  json::bounded<point, 3> corners;
  double scale = 0;
  bool closed = false;
  std::uint8_t layer = 0;
  std::int64_t big = 0;
  std::uint64_t ubig = 0;
  static constexpr auto json =
      json::fields("name", &shape::name, "note", &shape::note, "origin", &shape::origin, "corners",
                   &shape::corners, "scale", &shape::scale, "closed", &shape::closed, "layer",
                   &shape::layer, "big", &shape::big, "ubig", &shape::ubig);
};

struct strict {
  std::uint32_t id = 0;
  static constexpr auto json = json::fields("id", &strict::id, json::refuse_unknown);
};

// A type with no members: an empty object.
struct nothing {
  static constexpr auto json = json::fields();
};

// A type described from outside (its namespace's json_fields).
struct legacy {
  std::int16_t code = 0;
};
constexpr auto json_fields(json::type_t<legacy>) { return json::fields("code", &legacy::code); }

// Names that need RFC 6901's escapes in a pointer.
struct odd_names {
  std::int32_t slash = 0;
  std::int32_t tilde = 0;
  static constexpr auto json = json::fields("a/b", &odd_names::slash, "c~d", &odd_names::tilde);
};

struct writes_spans {
  std::span<const point> points;
  std::array<std::uint16_t, 2> pair{};
  std::optional<bool> maybe;
  static constexpr auto json = json::fields("points", &writes_spans::points, "pair",
                                            &writes_spans::pair, "maybe", &writes_spans::maybe);
};

// A store over an exact-size heap buffer, so ASan sees a write past what was handed out.
struct store {
  explicit store(std::size_t room) : bytes(new char[room == 0 ? 1 : room]), size(room) {}
  void* allocate(std::size_t n, std::size_t align) noexcept {
    (void)align; // only chars here
    if (size - used < n)
      return nullptr;
    void* const at = bytes.get() + used;
    used += n;
    return at;
  }
  std::unique_ptr<char[]> bytes;
  std::size_t size;
  std::size_t used = 0;
};

// Reads `text` from an exact-size heap copy.
template <class T>
struct read_out {
  json::read_result<T> result;
  std::unique_ptr<char[]> copy;
};
template <class T>
read_out<T> read_copy(std::string_view text, store& s) {
  read_out<T> out{json::read_result<T>{T{}},
                  std::make_unique<char[]>(text.empty() ? 1 : text.size())};
  std::memcpy(out.copy.get(), text.data(), text.size());
  out.result = json::read<T>(std::string_view(out.copy.get(), text.size()), s);
  return out;
}

// The refusal reading `text` as a T: code and pointer.
struct refusal {
  error code;
  std::string pointer;
};
template <class T>
refusal refused(std::string_view text, std::size_t room = 256) {
  store s(room);
  const auto r = read_copy<T>(text, s);
  REQUIRE(!r.result.has_value());
  return {r.result.error().code, std::string(r.result.error().pointer)};
}

template <class V>
std::string written(const V& value) {
  char buf[512];
  json::writer w{json::buffer_sink{buf}};
  json::write(w, value);
  REQUIRE(w.complete());
  return std::string(w.out().view());
}

constexpr std::string_view whole =
    R"({"name":"square","origin":{"x":-1,"y":2},"corners":[{"x":0,"y":0},{"x":3,"y":4}],)"
    R"("scale":0.1,"closed":true,"layer":255,"big":-9223372036854775808,)"
    R"("ubig":18446744073709551615})";

} // namespace

TEST_CASE("json fields: the description is checked and found by member or by function") {
  CHECK(json::described<point>);
  CHECK(json::described<legacy>);
  CHECK(!json::described<int>);
  CHECK(json::readable<shape>);
  CHECK(!json::readable<writes_spans>);
  CHECK(json::writable<writes_spans>);
  CHECK(!json::writable<char>);
  CHECK(!json::writable<std::optional<std::optional<int>>>);
  CHECK(json::writable<float>);
  CHECK(!json::writable<long double>);
  CHECK_EQ(json::depth<shape>, 3u);
  CHECK_EQ(json::depth<point>, 1u);
  static_assert(decltype(strict::json)::refuses_unknown && !decltype(point::json)::refuses_unknown);
}

TEST_CASE("json fields: a name is plain printable ASCII, nothing to escape") {
  using json::detail::plain_name;
  CHECK(plain_name("id"));
  CHECK(plain_name(" ~/{}"));
  CHECK(!plain_name(""));
  CHECK(!plain_name("a\"b"));
  CHECK(!plain_name("a\x5c\x5c"));
  CHECK(!plain_name("tab\t"));
  CHECK(!plain_name("\x7f"));
  CHECK(!plain_name("caf\xc3\xa9"));
}

TEST_CASE("json fields: one member under two names is refused, different members are not") {
  using json::detail::repeats_member;
  using across_field = json::field<point, std::int32_t>;
  const across_field a{"a", &point::across};
  const across_field b{"b", &point::across};
  const across_field d{"d", &point::down};
  const json::field<strict, std::uint32_t> id{"id", &strict::id};
  CHECK(!repeats_member());
  CHECK(!repeats_member(a));
  CHECK(!repeats_member(a, d));
  CHECK(!repeats_member(a, id, d));
  CHECK(repeats_member(a, b));
  CHECK(repeats_member(d, a, id, b));
  CHECK(repeats_member(a, d, id, d));
}

TEST_CASE("json fields: a type with no members reads and writes an empty object") {
  CHECK(json::described<nothing>);
  CHECK_EQ(decltype(nothing::json)::size, 0u);
  CHECK(!decltype(nothing::json)::refuses_unknown);
  CHECK_EQ(written(nothing{}), "{}");
  store s(64);
  CHECK(read_copy<nothing>("{}", s).result.has_value());
  CHECK(read_copy<nothing>(R"({"later":[1,2]})", s).result.has_value());
  CHECK_EQ(refused<nothing>("[]").code, error::wrong_type);
}

// The check is that this file compiles under GCC 14 (the functions above `namespace json`);
// the case reads one object so a failure names what it read.
TEST_CASE("json fields: a program with functions named like the walk's locals reads") {
  store s(64);
  const auto got = read_copy<point>(R"({"y":2,"x":1})", s).result;
  REQUIRE(got.has_value());
  CHECK_EQ(*got, (point{.across = 1, .down = 2}));
}

TEST_CASE("json fields: a whole described type reads, nested types and arrays included") {
  store s(64);
  const auto r = read_copy<shape>(whole, s);
  REQUIRE(r.result.has_value());
  const shape& v = *r.result;
  CHECK_EQ(v.name.view(), "square"sv);
  CHECK(!v.note.has_value());
  CHECK(v.origin == point{-1, 2});
  REQUIRE(v.corners.size() == 2u);
  CHECK(v.corners[1] == point{3, 4});
  CHECK_EQ(v.scale, 0.1);
  CHECK(v.closed);
  CHECK_EQ(v.layer, 255);
  CHECK_EQ(v.big, std::numeric_limits<std::int64_t>::min());
  CHECK_EQ(v.ubig, std::numeric_limits<std::uint64_t>::max());
  CHECK_EQ(s.used, 0u); // nothing escaped: nothing stored
}

TEST_CASE("json fields: written and read back, the same value and the same text") {
  store s(64);
  const auto first = read_copy<shape>(whole, s);
  REQUIRE(first.result.has_value());
  const std::string text = written(*first.result);
  CHECK_EQ(text, std::string(whole));
  const auto again = read_copy<shape>(text, s);
  REQUIRE(again.result.has_value());
  CHECK_EQ(written(*again.result), text);
}

namespace {
struct numbers {
  double real = 0;
  std::int64_t whole = 0;
  static constexpr auto json = json::fields("d", &numbers::real, "i", &numbers::whole);
};
} // namespace

TEST_CASE("json fields: doubles and 64-bit integers survive a round trip") {
  const double ds[] = {0.1, 1e-300, 5e-324, 1.7976931348623157e308, -2.5, 123456789.125};
  const std::int64_t is[] = {0, -1, std::numeric_limits<std::int64_t>::max(),
                             std::numeric_limits<std::int64_t>::min()};
  for (const double d : ds)
    for (const std::int64_t i : is) {
      store s(8);
      const std::string text = written(numbers{d, i});
      const auto back = read_copy<numbers>(text, s);
      REQUIRE(back.result.has_value());
      CHECK_EQ(back.result->real, d);
      CHECK_EQ(back.result->whole, i);
    }
}

TEST_CASE("json fields: escaped strings decode into the store, surrogate pairs included") {
  store s(64);
  // "a\"bé😀" with each backslash written as \x5c.
  const auto r = read_copy<shape>(
      "{\"name\":\"q\x5c\"\x5cu00e9\",\"note\":\"a\x5cud83d\x5cude00\x5cn\",\"origin\":{\"x\":0,"
      "\"y\":0},\"corners\":[],\"scale\":0,\"closed\":false,\"layer\":0,\"big\":0,\"ubig\":0}",
      s);
  REQUIRE(r.result.has_value());
  CHECK_EQ(r.result->name.view(), "q\"\xc3\xa9"sv);
  REQUIRE(r.result->note.has_value());
  CHECK_EQ(*r.result->note, "a\xf0\x9f\x98\x80\n"sv);
  CHECK(s.used > 0);
  // Written back: the quote and the newline escaped, the rest as UTF-8.
  CHECK_EQ(written(r.result->name), "\"q\x5c\"\xc3\xa9\"");
}

TEST_CASE("json fields: a member name with escapes matches its member") {
  store s(8);
  const auto r = read_copy<point>("{\"\x5cu0078\":7,\"y\":1}", s);
  REQUIRE(r.result.has_value());
  CHECK_EQ(r.result->across, 7);
}

TEST_CASE("json fields: optionals are omitted when empty and read as empty from null") {
  writes_spans w;
  CHECK_EQ(written(w), R"({"points":[],"pair":[0,0]})");
  const point ps[] = {{1, 2}};
  w.points = ps;
  w.pair = {7, 8};
  w.maybe = false;
  CHECK_EQ(written(w), R"({"points":[{"x":1,"y":2}],"pair":[7,8],"maybe":false})");
  CHECK_EQ(written(std::optional<int>{}), "null");
  store s(8);
  const auto r = read_copy<shape>(
      R"({"name":"","note":null,"origin":{"x":0,"y":0},"corners":[],"scale":0,"closed":false,)"
      R"("layer":0,"big":0,"ubig":0})",
      s);
  REQUIRE(r.result.has_value());
  CHECK(!r.result->note.has_value());
}

TEST_CASE("json fields: an unknown member is skipped, or refused under refuse_unknown") {
  store s(8);
  const auto r = read_copy<point>(R"({"x":1,"extra":{"a":[1,{"b":null}]},"y":2})", s);
  REQUIRE(r.result.has_value());
  CHECK(*r.result == point{1, 2});
  const refusal u = refused<strict>(R"({"id":1,"other":2})");
  CHECK_EQ(u.code, error::unknown_member);
  CHECK_EQ(u.pointer, "/other");
}

TEST_CASE("json fields: a missing required member is refused with its own pointer") {
  const refusal m = refused<shape>(
      R"({"name":"n","origin":{"x":0},"corners":[],"scale":0,"closed":false,"layer":0,)"
      R"("big":0,"ubig":0})");
  CHECK_EQ(m.code, error::missing_member);
  CHECK_EQ(m.pointer, "/origin/y");
  const refusal top = refused<point>(R"({"y":1})");
  CHECK_EQ(top.code, error::missing_member);
  CHECK_EQ(top.pointer, "/x");
}

TEST_CASE("json fields: a duplicate member is refused") {
  const refusal d = refused<point>(R"({"x":1,"y":2,"x":3})");
  CHECK_EQ(d.code, error::duplicate_member);
  CHECK_EQ(d.pointer, "/x");
}

TEST_CASE("json fields: a value of the wrong type, null included, is refused where it is") {
  const refusal s1 = refused<point>(R"({"x":"1","y":2})");
  CHECK_EQ(s1.code, error::wrong_type);
  CHECK_EQ(s1.pointer, "/x");
  const refusal n = refused<point>(R"({"x":1,"y":null})");
  CHECK_EQ(n.code, error::wrong_type);
  CHECK_EQ(n.pointer, "/y");
  const refusal top = refused<point>("[]");
  CHECK_EQ(top.code, error::wrong_type);
  CHECK_EQ(top.pointer, "");
  const refusal b = refused<shape>(
      R"({"name":"n","origin":{"x":0,"y":0},"corners":[{"x":0,"y":0},{"x":true,"y":0}]})");
  CHECK_EQ(b.code, error::wrong_type);
  CHECK_EQ(b.pointer, "/corners/1/x");
  CHECK_EQ(refused<shape>(R"({"name":5})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"closed":1})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"corners":{}})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"corners":{"x":0}})").pointer, "/corners");
  CHECK_EQ(refused<shape>(R"({"origin":[]})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"origin":1})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"scale":"0"})").code, error::wrong_type);
  CHECK_EQ(refused<shape>(R"({"note":1})").code, error::wrong_type);
}

TEST_CASE("json fields: an integer out of its type's range or with a fraction is refused") {
  const refusal r = refused<shape>(R"({"layer":256})");
  CHECK_EQ(r.code, error::out_of_range);
  CHECK_EQ(r.pointer, "/layer");
  CHECK_EQ(refused<shape>(R"({"layer":-1})").code, error::out_of_range);
  CHECK_EQ(refused<shape>(R"({"big":9223372036854775808})").code, error::out_of_range);
  CHECK_EQ(refused<shape>(R"({"layer":1.5})").code, error::not_integer);
  CHECK_EQ(refused<shape>(R"({"scale":1e999})").code, error::out_of_range);
}

TEST_CASE("json fields: an array or string over its bound is refused") {
  const refusal a = refused<shape>(R"({"corners":[{"x":0,"y":0},{"x":0,"y":0},{"x":0,"y":0},5]})");
  CHECK_EQ(a.code, error::too_long);
  CHECK_EQ(a.pointer, "/corners/3");
  const refusal t = refused<shape>(R"({"name":"0123456789abcdefg"})");
  CHECK_EQ(t.code, error::too_long);
  CHECK_EQ(t.pointer, "/name");
  store s(8);
  const auto exact = read_copy<json::bounded<char, 16>>(R"("0123456789abcdef")", s);
  REQUIRE(exact.result.has_value());
  CHECK_EQ(exact.result->size(), 16u);
}

TEST_CASE("json fields: text that is not JSON is refused with the reader's code") {
  CHECK_EQ(refused<point>(R"({"x":1,"y":2)").code, error::unexpected_end);
  CHECK_EQ(refused<point>(R"({"x":1,"y":2} 3)").code, error::trailing_content);
  CHECK_EQ(refused<point>(R"({"x":01,"y":2})").code, error::invalid_number);
  CHECK_EQ(refused<point>("").code, error::unexpected_end);
  // Nesting past the type's depth and extra_depth, in a skipped member.
  // The object is one level; the member's arrays may add extra_depth more.
  const std::string nested = R"({"x":1,"y":2,"z":)" + std::string(json::extra_depth + 1, '[') +
                             std::string(json::extra_depth + 1, ']') + "}";
  CHECK_EQ(refused<point>(nested).code, error::too_deep);
  const std::string fits = R"({"x":1,"y":2,"z":)" + std::string(json::extra_depth, '[') +
                           std::string(json::extra_depth, ']') + "}";
  store s(8);
  CHECK(read_copy<point>(fits, s).result.has_value());
}

TEST_CASE("json fields: a text cut off keeps the reader's code at a full array and a strict "
          "object") {
  // The array is full when the text ends: the reader's end, not too_long.
  CHECK_EQ(refused<shape>(R"({"corners":[{"x":0,"y":0},{"x":0,"y":0},{"x":0,"y":0},)").code,
           error::unexpected_end);
  // A refusing object cut off where a member name is due: the reader's end, not
  // unknown_member.
  CHECK_EQ(refused<strict>(R"({"id":1,)").code, error::unexpected_end);
}

// RFC 6901's pointer names the member concerned: a text that ends (or breaks) where an
// object's `,` or `}` is due concerns that object, its last member's value being whole.
TEST_CASE("json fields: a text cut off after a member's value names the object, not the "
          "member") {
  // Exact-size heap copies (refused), so ASan sees a read past the end.
  const refusal top = refused<shape>(R"({"name":"a")");
  CHECK_EQ(top.code, error::unexpected_end);
  CHECK_EQ(top.pointer, "");
  const refusal inner = refused<shape>(R"({"origin":{"x":1)");
  CHECK_EQ(inner.code, error::unexpected_end);
  CHECK_EQ(inner.pointer, "/origin");
  CHECK_EQ(refused<shape>(R"({"corners":[{"x":0,"y":0})").pointer, "/corners");
  CHECK_EQ(refused<shape>(R"({"name":"a"])").pointer, ""); // the wrong close: the object's
  // A view into a longer buffer whose next byte would close the object.
  store s(64);
  constexpr std::string_view longer = R"({"name":"a"})";
  const auto cut = json::read<shape>(longer.substr(0, longer.size() - 1), s);
  REQUIRE(!cut.has_value());
  CHECK_EQ(cut.error().code, error::unexpected_end);
  CHECK_EQ(cut.error().pointer, ""sv);
  // Cut off inside or before the value, the member's own pointer stays.
  CHECK_EQ(refused<shape>(R"({"name":"a)").pointer, "/name");
  CHECK_EQ(refused<shape>(R"({"name":)").pointer, "/name");
}

TEST_CASE("json fields: a pointer escapes ~ and / in member names") {
  const refusal r = refused<odd_names>(R"({"a/b":"no"})");
  CHECK_EQ(r.pointer, "/a~1b");
  const refusal m = refused<odd_names>(R"({"a/b":1})");
  CHECK_EQ(m.code, error::missing_member);
  CHECK_EQ(m.pointer, "/c~0d");
  // The store is sized for the name's escaped length before it is escaped: room for the
  // five bytes alone is not room enough, and the pointer is lost, not written past it.
  CHECK_EQ(refused<odd_names>(R"({"a/b":1})", 5).pointer, "");
}

TEST_CASE("json fields: a full store refuses an escaped string and loses the pointer") {
  store s(3);
  const auto r = read_copy<shape>("{\"note\":\"\x5cn12345\"}", s);
  REQUIRE(!r.result.has_value());
  CHECK_EQ(r.result.error().code, error::overflow);
  CHECK(r.result.error().pointer_lost);
  CHECK(r.result.error().pointer.empty());
}

TEST_CASE("json fields: a type described from outside reads and writes") {
  store s(8);
  const auto r = read_copy<legacy>(R"({"code":-3})", s);
  REQUIRE(r.result.has_value());
  CHECK_EQ(r.result->code, -3);
  CHECK_EQ(written(legacy{12}), R"({"code":12})");
}

TEST_CASE("json fields: bounded holds text and elements up to its capacity") {
  json::bounded<char, 4> t = "ab";
  CHECK_EQ(t.view(), "ab"sv);
  CHECK(t.assign("abcd"));
  CHECK(!t.assign("abcde"));
  CHECK_EQ(t.view(), "abcd"sv);
  json::bounded<int, 2> b;
  CHECK(b.push_back(1));
  CHECK(b.push_back(2));
  CHECK(!b.push_back(3));
  CHECK(b.full());
  CHECK_EQ(b.span().size(), 2u);
  b.clear();
  CHECK(b.empty());
}

TEST_CASE("json fields: bounded's resize resets the elements it adds, unless kept") {
  json::bounded<int, 2> b;
  CHECK(b.push_back(7));
  b.clear();
  b.resize(1);
  CHECK_EQ(b[0], 0);
  b.storage()[1] = 9;
  b.resize(2, true);
  CHECK_EQ(b[1], 9);
}
