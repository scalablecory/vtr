// Standard containers, `members` and the words around a member (fields.hpp, members.hpp,
// bind.hpp; decision 0255 items 3 and 4): what is read, kept, refused and written again.
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>
#include <memory_resource>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/testing/testing.hpp>

namespace json = vtr::json;
using json::error;
using namespace std::literals;

namespace {

struct folder {
  std::string path;
  std::vector<std::string> skip;
  static constexpr auto json = json::members();
  friend bool operator==(const folder&, const folder&) = default;
};

struct settings {
  std::string target;
  std::uint16_t port = 8080;
  std::optional<int> days = 7;
  std::optional<int> hours = 3;
  std::vector<int> ports = {80, 81};
  std::vector<folder> folders;
  std::map<std::string, float> weights;
  std::vector<bool> flags;
  std::array<int, 3> unread{}; // never read, so written only
  static constexpr auto json =
      json::fields("target", &settings::target, "port", json::or_default(&settings::port), "days",
                   json::or_default(&settings::days), "hours", &settings::hours, "ports",
                   json::at_most(3, json::or_default(&settings::ports)), "folders",
                   json::or_default(&settings::folders), "weights",
                   json::or_default(json::at_most(2, &settings::weights)), "flags",
                   json::or_default(&settings::flags));
};

template <class T>
error refused(std::string_view text) {
  const auto got = json::read<T>(text);
  REQUIRE(!got.has_value());
  return got.error().code;
}

// 32 members, the most.
struct widest {
  int a1 = 1, a2 = 2, a3 = 3, a4 = 4, a5 = 5, a6 = 6, a7 = 7, a8 = 8;
  int b1 = 1, b2 = 2, b3 = 3, b4 = 4, b5 = 5, b6 = 6, b7 = 7, b8 = 8;
  int c1 = 1, c2 = 2, c3 = 3, c4 = 4, c5 = 5, c6 = 6, c7 = 7, c8 = 8;
  int d1 = 1, d2 = 2, d3 = 3, d4 = 4, d5 = 5, d6 = 6, d7 = 7, last = 32;
  static constexpr auto json = json::members();
};

struct one {
  int only = 0;
  static constexpr auto json = json::members();
};
struct none {
  static constexpr auto json = json::members();
};

struct mixed { // what an initializer list counts wrongly when it is not looked at closely
  std::array<int, 3> three{};
  json::bounded<char, 8> name;
  std::optional<std::string> note;
  folder inside;
  std::string_view view;
  int after = 0;
  static constexpr auto json =
      json::members(json::or_default(&mixed::note, &mixed::after), json::refuse_unknown);
};

// A structured binding takes a std::array as well as a struct: every count's branch, each
// reference on its own element.
template <std::size_t N>
void check_tie() {
  std::array<int, N> each{};
  const auto tied = json::detail::tie_members<N>(each);
  static_assert(std::tuple_size_v<std::remove_const_t<decltype(tied)>> == N);
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    CHECK(((&std::get<I>(tied) == &each[I]) && ...));
  }(std::make_index_sequence<N>{});
}

struct texts {
  std::string name;
  std::string_view view;
  json::bounded<char, 9> fixed;
  std::span<const int> list;
  static constexpr auto json =
      json::fields("name", json::at_most(3, &texts::name), "view",
                   json::at_most(3, json::or_default(&texts::view)), "fixed",
                   json::at_most(3, json::or_default(&texts::fixed)), "list",
                   json::at_most(2, json::or_default(&texts::list)));
};

// A struct that says nothing itself.
struct range {
  int low = 0;
  int high = 9;
};
constexpr auto json_fields(json::type_t<range>) {
  return json::members(json::or_default(&range::low, &range::high));
}

// As a program makes them: the memory is in the member's initializer.
std::pmr::memory_resource* lines_memory = std::pmr::null_memory_resource();
struct kept_lines {
  std::pmr::vector<std::pmr::string> lines{lines_memory};
  std::pmr::map<std::pmr::string, std::pmr::string> named{lines_memory};
  static constexpr auto json = json::members();
};

} // namespace

TEST_CASE("json-containers: strings, lists and maps are read and written as they are") {
  const auto got = json::read<settings>(
      R"({"target":"\u00fcber","port":1,"days":null,"hours":4,"ports":[1,2,3],)"
      R"("folders":[{"path":"/a","skip":["*.o","\n"]},{"skip":[],"path":""}],)"
      R"("weights":{"b":0.1,"a\u0062":2},"flags":[true,false,true]})");
  REQUIRE(got.has_value());
  CHECK(got->target == "\u00fcber");
  CHECK_EQ(got->port, 1);
  CHECK(!got->days.has_value());
  CHECK_EQ(*got->hours, 4);
  CHECK(got->ports == std::vector<int>({1, 2, 3}));
  CHECK(got->folders == std::vector<folder>({{"/a", {"*.o", "\n"}}, {"", {}}}));
  CHECK(got->weights == std::map<std::string, float>({{"ab", 2.0f}, {"b", 0.1f}}));
  CHECK(got->flags == std::vector<bool>({true, false, true}));
  CHECK_EQ(json::to_text(*got),
           "{\"target\":\"\u00fcber\",\"port\":1,\"hours\":4,\"ports\":[1,2,3],"
           "\"folders\":[{\"path\":\"/a\",\"skip\":[\"*.o\",\"\\n\"]},{\"path\":\"\",\"skip\":[]}],"
           "\"weights\":{\"ab\":2,\"b\":0.1},\"flags\":[true,false,true]}");
}

TEST_CASE("json-containers: or_default keeps the struct's value, for an absent member alone") {
  const auto got = json::read<settings>(R"({"target":""})");
  REQUIRE(got.has_value());
  CHECK_EQ(got->port, 8080);
  CHECK_EQ(got->days.value_or(-1), 7);
  CHECK(!got->hours.has_value()); // an optional without the word is emptied
  CHECK(got->ports == std::vector<int>({80, 81}));
  CHECK(refused<settings>("{}") == error::missing_member);
  CHECK(refused<settings>(R"({"target":"","port":null})") == error::wrong_type);
  // One that is there takes the place of what the struct has.
  const auto replaced = json::read<settings>(R"({"target":"","ports":[443]})");
  REQUIRE(replaced.has_value());
  CHECK(replaced->ports == std::vector<int>({443}));
}

TEST_CASE("json-containers: at_most is the last length that is read") {
  std::array<std::byte, 256> room;
  const auto code = [&](std::string_view text) {
    std::pmr::monotonic_buffer_resource memory(room.data(), room.size(),
                                               std::pmr::null_memory_resource());
    struct {
      std::pmr::memory_resource* from;
      void* allocate(std::size_t n, std::size_t align) noexcept { return from->allocate(n, align); }
    } store{&memory};
    const auto got = json::read<texts>(text, store);
    return got.has_value() ? error{} : got.error().code;
  };
  CHECK(code(R"({"name":"abc"})") == error{});
  CHECK(code(R"({"name":"\u0061\u0062\u0063"})") == error{}); // three bytes, however written
  CHECK(code(R"({"name":"\u0061bcd"})") == error::too_long);
  CHECK(code(R"({"name":"abcd"})") == error::too_long);
  CHECK(code("{\"name\":\"\u00fc\u00fc\"}") == error::too_long); // four bytes
  CHECK(code(R"({"name":"","view":"abc"})") == error{});
  CHECK(code(R"({"name":"","view":"abcd"})") == error::too_long);
  CHECK(code(R"({"name":"","fixed":"abc"})") == error{});
  CHECK(code(R"({"name":"","fixed":"abcd"})") == error::too_long);
  CHECK(code(R"({"name":"","list":[1,2]})") == error{});
  CHECK(code(R"({"name":"","list":[1,2,3]})") == error::too_long);
  CHECK(refused<settings>(R"({"target":"","ports":[1,2,3,4]})") == error::too_long);
  CHECK(json::read<settings>(R"({"target":"","weights":{"a":1,"b":2}})").has_value());
  CHECK(refused<settings>(R"({"target":"","weights":{"a":1,"b":2,"c":3}})") == error::too_long);
}

TEST_CASE("json-containers: a refusal inside a container says where") {
  const auto where = [](std::string_view text) {
    const auto got = json::read<settings>(text);
    REQUIRE(!got.has_value());
    return std::string(json::describe(got.error().code)) + " " + got.error().pointer;
  };
  CHECK_EQ(where(R"({"target":"","folders":[{"path":"","skip":[]},{"path":"","skip":[1]}]})"),
           "value of the wrong type /folders/1/skip/0");
  CHECK_EQ(where(R"({"target":"","weights":{"a":1,"\u0061":2}})"), "member named twice /weights/a");
  CHECK_EQ(where(R"({"target":"","weights":{"a/b":true}})"),
           "value of the wrong type /weights/a~1b");
  CHECK_EQ(where(R"({"target":"","weights":{"a":1e39}})"), "number out of range /weights/a");
  CHECK_EQ(where(R"({"target":"","weights":[]})"), "value of the wrong type /weights");
  CHECK_EQ(where(R"({"target":"","flags":[true,1]})"), "value of the wrong type /flags/1");
  CHECK_EQ(where(R"({"target":"","ports":[1,)"), "unexpected end of text /ports/1");
  CHECK_EQ(where(R"({"target":"","folders":[{"path":""}]})"),
           "required member missing /folders/0/skip");
}

TEST_CASE("json-containers: a float has the digits of a float") {
  CHECK_EQ(json::to_text(0.1f), "0.1");
  CHECK_EQ(json::to_text(std::vector<float>{1.0f, -3.5f, 16777216.0f}), "[1,-3.5,16777216]");
  // Rounded once, from the text: by way of a double this would end at its neighbour.
  CHECK_EQ(*json::read<float>("1.00000017881393432617187499"), 0x1.000002p0f);
  CHECK(refused<float>("3.5e38") == error::out_of_range);
  CHECK(json::to_float("01").error() == error::invalid_number);
  CHECK(json::to_float("1x").error() == error::invalid_number);
  char room[64];
  json::writer w{json::buffer_sink{room}};
  w.begin_array();
  w.single(0.1f);
  w.value(0.1f); // as a double, as ever
  w.end_array();
  CHECK_EQ(w.out().view(), "[0.1,0.10000000149011612]"sv);
}

TEST_CASE("json-containers: a container that names its memory keeps it") {
  std::array<std::byte, 4096> room;
  std::pmr::monotonic_buffer_resource memory(room.data(), room.size(),
                                             std::pmr::null_memory_resource());
  lines_memory = &memory;
  std::pmr::memory_resource* const before =
      std::pmr::set_default_resource(std::pmr::null_memory_resource());
  const auto got = json::read<kept_lines>(
      R"({"lines":["a line of more than 15 letters","b"],)"
      R"("named":{"a name of more than 15 letters":"a value of more than 15 letters"}})");
  std::pmr::set_default_resource(before);
  REQUIRE(got.has_value());
  CHECK(got->lines.get_allocator().resource() == &memory);
  CHECK(got->lines[0].get_allocator().resource() == &memory);
  CHECK(got->named.begin()->first.get_allocator().resource() == &memory);
  CHECK(got->named.begin()->second == "a value of more than 15 letters");
}

TEST_CASE("json-containers: members finds every count, name and order") {
  [&]<std::size_t... N>(std::index_sequence<N...>) {
    (check_tie<N + 1>(), ...);
  }(std::make_index_sequence<json::detail::most_members>{});
  CHECK_EQ(json::to_text(one{5}), "{\"only\":5}");
  CHECK_EQ(json::to_text(none{}), "{}");
  constexpr auto d = json::description_of<widest>();
  static_assert(d.size == 32);
  CHECK(std::get<0>(d.items).name == "a1");
  CHECK(std::get<31>(d.items).name == "last");
  const auto wide = json::read<widest>(json::to_text(widest{.a1 = 9}));
  REQUIRE(wide.has_value());
  CHECK_EQ(wide->a1, 9);
  CHECK_EQ(wide->last, 32);
}

TEST_CASE("json-containers: members takes each member as one, whatever it is made of") {
  constexpr auto d = json::description_of<mixed>();
  static_assert(d.size == 6);
  static_assert(d.refuses_unknown);
  CHECK(std::get<0>(d.items).name == "three");
  CHECK(std::get<3>(d.items).name == "inside");
  CHECK(!std::get<0>(d.items).keeps_default);
  CHECK(std::get<2>(d.items).keeps_default);
  CHECK(!std::get<3>(d.items).keeps_default);
  CHECK(std::get<5>(d.items).keeps_default);
  mixed value;
  value.three = {1, 2, 3};
  value.name = "n";
  value.inside.path = "/p";
  value.after = 4;
  CHECK_EQ(json::to_text(value),
           R"({"three":[1,2,3],"name":"n","inside":{"path":"/p","skip":[]},"view":"","after":4})");
}

TEST_CASE("json-containers: a struct is described by all its members from outside, too") {
  const auto got = json::read<range>(R"({"low":-3})");
  REQUIRE(got.has_value());
  CHECK_EQ(got->low, -3);
  CHECK_EQ(got->high, 9);
  CHECK(json::to_text(*got) == R"({"low":-3,"high":9})");
}

// A list that keeps no element: it makes each as it is reached, and can only be moved.
int made = 0;
struct squares {
  int count = 0;
  squares() = default;
  explicit squares(int n) : count(n) {}
  squares(squares&&) = default;
  squares& operator=(squares&&) = default;
  struct square {
    int of = 0;
    int is = 0;
    static constexpr auto json = json::members();
  };
  struct iterator {
    int at = 0;
    square operator*() const {
      ++made;
      return {at, at * at};
    }
    iterator& operator++() {
      ++at;
      return *this;
    }
    bool operator==(const iterator&) const = default;
  };
  [[nodiscard]] std::size_t size() const { return static_cast<std::size_t>(count); }
  [[nodiscard]] iterator begin() const { return {0}; }
  [[nodiscard]] iterator end() const { return {count}; }
};
struct squares_page {
  squares found;
  std::optional<std::int64_t> next;
  std::optional<int> note;
  static constexpr auto json = json::members(json::null_when_empty(&squares_page::next));
};
struct both_words {
  std::optional<std::string> name = "as made";
  static constexpr auto json = json::fields(
      "name", json::at_most(4, json::or_default(json::null_when_empty(&both_words::name))));
};
struct itself { // its elements are of its own type, as a path's are
  [[nodiscard]] std::size_t size() const { return 0; }
  [[nodiscard]] const itself* begin() const { return this; }
  [[nodiscard]] const itself* end() const { return this; }
};

TEST_CASE("json-containers: any list that can be gone through is written, each element once") {
  made = 0;
  const squares_page page{squares(3), 9, std::nullopt};
  CHECK_EQ(json::to_text(page),
           R"({"found":[{"of":0,"is":0},{"of":1,"is":1},{"of":2,"is":4}],"next":9})");
  CHECK_EQ(made, 3);
  CHECK_EQ(json::to_text(squares(1)), R"([{"of":0,"is":0}])");
  CHECK_EQ(json::to_text(std::deque<int>{3, 1}), "[3,1]");
  CHECK_EQ(json::to_text(std::set<std::string>{"b", "a"}), R"(["a","b"])");
  CHECK_EQ(json::to_text(std::deque<std::set<int>>{{2, 1}, {}}), "[[1,2],[]]");
  CHECK_EQ(json::depth<squares_page>, 3u);
  CHECK(!json::readable<squares>);
  CHECK(!json::readable<std::deque<int>>);
  CHECK(!json::writable<itself>);
  CHECK(!json::writable<std::deque<char>>);
  CHECK(!json::writable<std::deque<std::optional<int>>>);
  CHECK(!json::writable<std::map<int, int>>);
}

TEST_CASE("json-containers: null_when_empty writes the null, and without it nothing is written") {
  CHECK_EQ(json::to_text(squares_page{}), R"({"found":[],"next":null})");
  CHECK_EQ(json::to_text(both_words{std::nullopt}), R"({"name":null})");
  CHECK_EQ(json::to_text(both_words{"abc"}), R"({"name":"abc"})");
  // The other words around it hold.
  CHECK(json::read<both_words>("{}").value().name == "as made"); // NOLINT(value-call)
  CHECK(!json::read<both_words>(R"({"name":null})")->name.has_value());
  CHECK_EQ(json::read<both_words>(R"({"name":"abcde"})").error().code, json::error::too_long);
}

TEST_CASE("json-containers: which types are read, written and own what they hold") {
  CHECK(json::readable<std::vector<folder>>);
  CHECK(json::readable<std::map<std::string, std::vector<double>>>);
  CHECK(!json::readable<std::unordered_map<std::string, int>>);
  CHECK(!json::writable<std::unordered_map<std::string, int>>);
  CHECK(!json::readable<std::map<int, int>>);
  CHECK(!json::readable<std::multimap<std::string, int>>);
  CHECK(!json::readable<std::vector<char>>);
  CHECK(!json::readable<std::vector<std::optional<int>>>);
  CHECK(json::readable<std::span<const std::string_view>>);
  CHECK(!json::readable<std::span<const std::string>>); // nothing in a store is destroyed
  CHECK(json::writable<std::span<const std::string>>);
  CHECK(!json::readable<std::span<int>>);
  CHECK(!json::readable<std::array<int, 2>>);
  CHECK(json::owning<settings>);
  CHECK(!json::owning<mixed>);
  CHECK(!json::owning<std::vector<std::optional<std::string_view>>>);
  CHECK(json::reads_without_throw<std::span<const int>>);
  CHECK(json::reads_without_throw<range>);
  CHECK(!json::reads_without_throw<std::optional<std::string>>);
  // The text of a loop has to stay, whether it is const or not.
  using numbers = json::each<int>;
  CHECK(!std::is_constructible_v<numbers, std::string>);
  CHECK(!std::is_constructible_v<numbers, const std::string>);
  CHECK(std::is_constructible_v<numbers, const std::string&>);
  CHECK(std::is_constructible_v<numbers, std::string&>);
  CHECK_EQ(json::depth<settings>, 4u); // folders, a folder, skip
  CHECK_EQ((json::depth<std::map<std::string, std::vector<int>>>), 2u);
}
