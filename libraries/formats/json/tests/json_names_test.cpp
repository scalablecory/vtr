// Enumerations by their names (names.hpp), read and written, with a heap and without.
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/testing/testing.hpp>

namespace json = vtr::json;
using json::error;

namespace shop {
enum class level { debug = 10, info = 20, error = 30, off = 99 };
constexpr auto json_names(level) {
  return json::names("debug", level::debug, "info", level::info, "error", level::error);
}
enum class taste : std::uint8_t { sweet, sour };
constexpr auto json_names(taste) {
  return json::names("s\u00fc\u00df", taste::sweet, "", taste::sour);
}
struct cup {
  enum size { small, large }; // of a class, and none of `enum class`
  friend constexpr auto json_names(size) { return json::names("S", small, "L", large); }
};
enum class nameless { one };
} // namespace shop

namespace {
struct logging { // `log` is a function of Windows' headers
  shop::level level = shop::level::info;
  std::optional<shop::level> file;
  std::vector<shop::level> list;
  std::map<std::string, shop::level> by_part;
  static constexpr auto json =
      json::members(json::or_default(&logging::level, &logging::list, &logging::by_part));
};
struct glance { // with no heap
  std::span<const shop::level> list;
  json::bounded<shop::taste, 2> tastes;
  shop::cup::size size = shop::cup::small;
  static constexpr auto json = json::members(json::or_default(&glance::tastes, &glance::size));
};
struct plain {
  int count = 0;
  static constexpr auto json = json::members();
};

// A store of 256 bytes.
struct shelf {
  alignas(8) std::byte bytes[256];
  std::size_t used = 0;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    used = (used + align - 1) / align * align;
    if (n > sizeof(bytes) - used)
      return nullptr;
    return bytes + std::exchange(used, used + n);
  }
};
} // namespace

TEST_CASE("json names: a member, an optional, a list and a map read values by their names") {
  const auto got = json::read<logging>(
      R"({"level": "debug", "file": "error", "list": ["info", "debug"], "by_part": {"net": "error"}})");
  REQUIRE(got.has_value());
  CHECK(got->level == shop::level::debug);
  CHECK(got->file == shop::level::error);
  CHECK((got->list == std::vector{shop::level::info, shop::level::debug}));
  CHECK((got->by_part.size() == 1 && got->by_part.at("net") == shop::level::error));

  const auto absent = json::read<logging>(R"({"file": null})");
  REQUIRE(absent.has_value());
  CHECK(absent->level == shop::level::info);
  CHECK(!absent->file.has_value());
}

TEST_CASE("json names: an unknown name is refused with the names that there are") {
  const std::string_view text = R"({"level": "info", "list": ["debug", "verbose"]})";
  const auto got = json::read<logging>(text);
  REQUIRE(!got.has_value());
  CHECK(got.error().code == error::unknown_name);
  CHECK_EQ(got.error().pointer, "/list/1");
  CHECK_EQ(got.error().names, "debug, info, error");
  CHECK_EQ(json::explain(text, got.error()),
           "1:37: none of the names debug, info, error (/list/1)\n"
           "  {\"level\": \"info\", \"list\": [\"debug\", "
           "\"verbose\"]}\n"
           "                                      ^");
  // A part of a name, one with more, and another case are other texts.
  for (const char* near : {R"("inf")", R"("infos")", R"("Info")", R"("")"}) {
    const auto wrong = json::read<shop::level>(near);
    CHECK((!wrong.has_value() && wrong.error().code == error::unknown_name));
  }
}

TEST_CASE("json names: a refusal for another reason has no names") {
  for (const char* other : {R"({"level": 20})", R"({"level": null})", R"({"level": )"}) {
    const auto got = json::read<logging>(other);
    REQUIRE(!got.has_value());
    CHECK(got.error().code != error::unknown_name);
    CHECK(got.error().names.empty());
  }
  CHECK(json::read<logging>(R"({"level": 20})").error().code == error::wrong_type);
}

TEST_CASE("json names: a name may be written with escapes, be empty and hold any letter") {
  CHECK(json::read<shop::level>("\"\x5cu0069nfo\"") == shop::level::info);
  CHECK(json::read<shop::taste>("\"s\u00fc\u00df\"") == shop::taste::sweet);
  CHECK(json::read<shop::taste>("\"s\x5cu00fc\x5cu00df\"") == shop::taste::sweet);
  CHECK(json::read<shop::taste>(R"("")") == shop::taste::sour);
}

TEST_CASE("json names: with a store, the refusal has the names too, and no heap is asked") {
  shelf store;
  const auto got = json::read<glance>(
      R"({"list": ["error", "info"], "tastes": ["", "s\u00fc\u00df"], "size": "L"})", store);
  REQUIRE(got.has_value());
  CHECK((got->list.size() == 2 && got->list[0] == shop::level::error));
  CHECK((got->tastes.size() == 2 && got->tastes[1] == shop::taste::sweet));
  CHECK(got->size == shop::cup::large);

  const auto refused = json::read<glance>(R"({"list": [], "size": "M"})", store);
  REQUIRE(!refused.has_value());
  CHECK(refused.error().code == error::unknown_name);
  CHECK_EQ(refused.error().names, "S, L");
  CHECK_EQ(refused.error().pointer, "/size");
  CHECK_EQ(std::string_view(json::describe(refused.error())), "none of the names");
  static_assert(json::reads_without_throw<glance>);

  json::reader in(R"("off")");
  const auto next = json::read_next<shop::level>(in, store);
  CHECK((!next.has_value() && next.error().names == "debug, info, error"));
}

TEST_CASE("json names: only a type with an enumeration has a refusal with names") {
  CHECK((std::same_as<json::read_result<plain>::error_type, json::read_failure>));
  CHECK((std::same_as<json::read_result<logging>::error_type, json::named_read_failure>));
}

TEST_CASE("json names: a value is written by its name, and one without a name is refused") {
  logging all;
  all.file = shop::level::debug;
  all.list = {shop::level::error};
  all.by_part["net"] = shop::level::info;
  CHECK_EQ(json::to_text(all),
           R"({"level":"info","file":"debug","list":["error"],"by_part":{"net":"info"}})");
  CHECK_EQ(json::to_text(shop::taste::sweet), "\"s\u00fc\u00df\"");

  all.level = shop::level::off;
  std::string (*volatile write)(const logging&) = json::to_text<logging>;
  bool thrown = false;
  try {
    (void)write(all);
  } catch (const vtr::invalid_argument& failure) {
    thrown = failure.is(error::unnamed_value);
  }
  CHECK(thrown);

  char room[64];
  json::writer out{json::buffer_sink(room)};
  json::write(out, std::vector{shop::level::debug, shop::level::off, shop::level::info});
  CHECK(out.failure() == error::unnamed_value);
  CHECK(!out.complete());
  CHECK_EQ(out.out().view(), "[\"debug\","); // and nothing after it
}

TEST_CASE("json names: an enumeration without names is no JSON") {
  CHECK((!json::readable<shop::nameless> && !json::writable<shop::nameless>));
  CHECK((json::readable<shop::level> && json::writable<shop::level>));
}

TEST_CASE("json names: a list of names takes no more memory than its shortest name says") {
  // `"",` is three bytes for each taste, `"info",` seven for a level.
  CHECK_EQ(json::most_memory<std::span<const shop::taste>>(300), 100 + sizeof(shop::taste));
  CHECK_EQ(json::most_memory<std::span<const shop::level>>(700), (100 + 1) * sizeof(shop::level));
}
