// json::room (memory.hpp): no text of the length that it is for fills it, whatever the text is,
// and the pointer of a refusal still has its place.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>
#include <vtr/json/memory.hpp>
#include <vtr/testing/testing.hpp>

namespace json = vtr::json;
using json::error;

namespace {
struct step {
  std::string_view at;
  float celsius = 0;
  static constexpr auto json = json::members();
};
struct plan {
  std::string_view name;
  std::span<const step> steps;
  static constexpr auto json = json::members(json::at_most(24, &plan::steps));
};
// Lists of five alignments, one in the other, in any order that a text likes.
struct part {
  std::span<const double> f64;
  std::span<const bool> yes;
  std::span<const std::uint16_t> u16;
  std::span<const std::int8_t> i8;
  std::optional<std::string_view> tag;
  static constexpr auto json =
      json::members(json::or_default(&part::f64, &part::yes, &part::u16, &part::i8));
};
struct mixed {
  std::span<const part> many;
  std::span<const std::uint32_t> u32;
  json::bounded<part, 2> two;
  static constexpr auto json =
      json::members(json::or_default(&mixed::many, &mixed::u32, &mixed::two));
};
// Its limits leave little to spare, and each short list puts the next one out of line.
struct pair {
  std::span<const std::uint16_t> low;
  std::span<const double> high;
  static constexpr auto json =
      json::members(json::at_most(1, &pair::low), json::at_most(1, &pair::high));
};
using pairs = json::bounded<pair, 16>;

// Whether `text` is read, or refused for a reason of its own with its pointer, by a room for
// texts of `N` bytes. The room is on the heap, at its size, so that ASan sees a byte past it.
template <class T, std::size_t N>
bool has_room(std::string_view text) {
  const auto memory = std::make_unique<json::room<T, N>>();
  const auto got = json::read<T>(text, *memory);
  return got.has_value() || (got.error().code != error::overflow && !got.error().pointer_lost);
}

// The dearest text of at most `bytes`: `element` again and again.
std::string repeated(std::string_view open, std::string_view element, std::string_view close,
                     std::size_t bytes) {
  std::string text(open);
  while (text.size() + element.size() + 1 + close.size() <= bytes) {
    text += element;
    text += ',';
  }
  if (text.back() == ',')
    text.pop_back();
  return text += close;
}

// Numbers for the test, the same in every run.
struct draws {
  std::uint64_t state;
  std::size_t below(std::size_t n) {
    state ^= state << 13, state ^= state >> 7, state ^= state << 17;
    return static_cast<std::size_t>(state % n);
  }
};
void add_list(std::string& text, draws& draw, std::string_view element) {
  text += '[';
  for (std::size_t n = draw.below(4); n > 0; --n) {
    text += element;
    text += n > 1 ? "," : "";
  }
  text += ']';
}
void add_part(std::string& text, draws& draw) {
  text += '{';
  bool first = true;
  const auto member = [&](std::string_view name) {
    if (draw.below(2) == 0)
      return false;
    text += first ? "" : ",";
    first = false;
    text += name;
    return true;
  };
  if (member(R"("i8":)"))
    add_list(text, draw, "1");
  if (member(R"("u16":)"))
    add_list(text, draw, "2");
  if (member(R"("f64":)"))
    add_list(text, draw, "0");
  if (member(R"("yes":)"))
    add_list(text, draw, "true");
  if (member(R"("tag":)"))
    text += R"("\n\t")";
  text += '}';
}
} // namespace

TEST_CASE("json room: a plan is read into it, texts with escapes too") {
  json::room<plan, 512> memory;
  const auto got = json::read<plan>(
      R"({"name": "caf\u00e9", "steps": [{"at": "06:00", "celsius": 21}, {"at": "\n", "celsius": 1}]})",
      memory);
  REQUIRE(got.has_value());
  CHECK_EQ(got->name, "caf\u00e9");
  REQUIRE(got->steps.size() == 2);
  CHECK_EQ(got->steps[1].at, "\n");
  // Within a pointer's length of the bound, or it would waste a board's memory.
  static_assert(sizeof(memory) < json::most_memory<plan>(512) + 80);
}

TEST_CASE("json room: the dearest texts of its length do not fill it") {
  constexpr std::size_t n = 200;
  CHECK((
      has_room<plan, n>(repeated(R"({"name":"","steps":[)", R"({"at":"","celsius":0})", "]}", n))));
  CHECK((has_room<plan, n>(repeated(R"({"steps":[],"name":")", R"(\n\n\n)", "\"}", n))));
  CHECK((has_room<mixed, n>(repeated(R"({"many":[)", "{}", "]}", n))));
  CHECK((has_room<mixed, n>(repeated(R"({"many":[)", R"({"i8":[1],"f64":[1]})", "]}", n))));
  CHECK((has_room<mixed, n>(repeated(R"({"u32":[)", "0", "]}", n))));
  CHECK((has_room<std::span<const std::uint8_t>, n>(repeated("[", "0", "]", n))));
  CHECK((has_room<std::string_view, n>(repeated("\"", R"(\n)", "\"", n))));
}

TEST_CASE("json room: what lists of two alignments lose between them has its place too") {
  constexpr std::size_t n = 500;
  const std::string text = repeated("[", R"({"low":[1],"high":[2]})", "]", 16 * 23 + 2);
  json::room<pairs, n> memory;
  const auto got = json::read<pairs>(text, memory);
  REQUIRE(got.has_value());
  REQUIRE(got->size() == 16);
  // The input does lose more than a pointer's place would cover.
  CHECK(16 * 2 * sizeof(double) >
        json::most_memory<pairs>(n) + json::detail::longest_pointer<pairs>());
  CHECK_EQ((*got)[15].high[0], 2.0);
}

TEST_CASE("json room: no text drawn at random fills it, whole or cut off or broken") {
  constexpr std::size_t n = 120;
  draws draw{0x9e3779b97f4a7c15u};
  std::size_t read_whole = 0;
  for (int round = 0; round < 20'000; ++round) {
    std::string text = draw.below(2) == 0 ? R"({"many":[)" : R"({"two":[)";
    add_part(text, draw);
    while (draw.below(4) != 0) {
      text += ',';
      add_part(text, draw);
    }
    text += R"(],"u32":)";
    add_list(text, draw, "3");
    text += '}';
    if (draw.below(3) == 0)
      text[draw.below(text.size())] = "]},:x\"0"[draw.below(7)];
    text.resize(text.size() < n ? text.size() : n);
    REQUIRE((has_room<mixed, n>(text)));
    json::room<mixed, n> memory;
    read_whole += json::read<mixed>(text, memory).has_value();
  }
  CHECK(read_whole > 2'000); // the draws are not all refused
}

namespace {
struct port {
  int number = 0;
  static constexpr auto json = json::members(json::refuse_unknown);
};
} // namespace
TEST_CASE("json room: a member that is refused for its name is pointed to, up to 32 bytes") {
  json::room<port, 100> memory;
  const std::string longest(32, 'x');
  const auto typo = json::read<port>("{\"" + longest + "\":1}", memory);
  REQUIRE(!typo.has_value());
  CHECK(typo.error().code == error::unknown_member);
  CHECK_EQ(typo.error().pointer, "/" + longest);
  memory.clear();
  const auto longer = json::read<port>("{\"y" + longest + "\":1}", memory);
  REQUIRE(!longer.has_value());
  CHECK(longer.error().code == error::unknown_member);
  CHECK((longer.error().pointer_lost && longer.error().pointer.empty()));
}

TEST_CASE("json room: a type that needs no memory has room for the pointer of its refusal") {
  using clock = json::bounded<json::bounded<int, 3>, 3>;
  json::room<clock, 100> memory;
  const auto got = json::read<clock>(R"([[1],[2,"3"]])", memory);
  REQUIRE(!got.has_value());
  CHECK_EQ(got.error().pointer, "/1/1");
  CHECK((json::room<int, 1000>::size == 1));
}

TEST_CASE("json room: a text that is longer is read until the memory is out") {
  using list = std::span<const std::uint32_t>;
  json::room<list, 20> memory;
  CHECK(json::read<list>("[1,2,         3         ,4]", memory).has_value());
  memory.clear();
  const auto got = json::read<list>(repeated("[", "1", "]", 200), memory);
  REQUIRE(!got.has_value());
  CHECK(got.error().code == error::overflow);
}

TEST_CASE("json room: clear makes all of it free again") {
  using list = std::span<const std::uint32_t>;
  json::room<list, 40> memory;
  const std::string text = repeated("[", "1", "]", 40);
  for (int i = 0; i < 5; ++i) {
    const auto got = json::read<list>(text, memory);
    REQUIRE(got.has_value());
    CHECK_EQ(got->size(), 19u);
    memory.clear();
  }
  CHECK(!std::is_copy_constructible_v<decltype(memory)>);
}

TEST_CASE("json room: a list that asks for more than there is gets nothing, and no text either") {
  json::room<std::span<const double>, 10> memory;
  constexpr std::size_t all = decltype(memory)::size;
  CHECK(memory.allocate(all + 1, 1) == nullptr);
  CHECK(memory.allocate(all + 1, 8) == nullptr);
  CHECK(memory.allocate(~std::size_t{0}, 8) == nullptr);
  REQUIRE(memory.allocate(1, 1) != nullptr);
  void* const first = memory.allocate(3, 2);
  REQUIRE(first != nullptr);
  auto* const second = static_cast<std::byte*>(memory.allocate(8, 8));
  REQUIRE(second != nullptr);
  CHECK_EQ(second - static_cast<std::byte*>(first), 8); // in line again
  CHECK(memory.allocate(all, 1) == nullptr);
}
