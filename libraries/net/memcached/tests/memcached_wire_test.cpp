// Commands and answers as bytes. What is random is held against tests/plain_reader.hpp, which
// reads the same in the slow and plain way.
#include "plain_reader.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vtr/memcached/wire.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using memcached::answer;
using memcached::command;
using kind = answer::kind;

namespace {

constexpr std::size_t most_value = 1000;

// An answer whose value is a copy, and `text` as a heap block of its own size.
plain::reading read(std::string_view text, std::size_t most = most_value) {
  const std::unique_ptr<std::byte[]> bytes(new std::byte[text.size()]);
  std::ranges::transform(text, bytes.get(), [](char each) { return static_cast<std::byte>(each); });
  const answer got = memcached::read_answer({bytes.get(), text.size()}, most);
  return {
      got.what,   got.size,
      got.number, std::string(reinterpret_cast<const char*>(got.value.data()), got.value.size()),
      got.token,  std::string(got.key)};
}
kind kind_of(std::string_view text) { return read(text).what; }

std::string head_of(const command& what) {
  std::array<char, memcached::most_command> room;
  return std::string(memcached::write_head(what, room));
}

bool same(const plain::reading& a, const plain::reading& b) {
  return a.what == b.what && a.size == b.size && a.number == b.number && a.value == b.value &&
         a.token == b.token && a.key == b.key;
}

} // namespace

TEST_CASE("memcached: a command is one line with its key and its number") {
  using enum command::kind;
  CHECK_EQ(head_of({.what = get, .key = "a", .number = 7}), "mg a k v O7\r\n");
  CHECK_EQ(head_of({.what = get, .key = "a", .number = 7, .seconds = 10}), "mg a k v c N10 O7\r\n");
  CHECK_EQ(head_of({.what = remove, .key = "a", .number = 0xffff'ffff}), "md a O4294967295\r\n");
  CHECK_EQ(head_of({.what = give_back, .key = "a", .number = 7, .token = 5}), "md a C5 O7\r\n");
  CHECK_EQ(head_of({.what = alive}), "mn\r\n");
  CHECK_EQ(
      head_of(
          {.what = fill, .key = "a", .number = 1, .token = 5, .value_size = 12, .seconds = 300}),
      "ms a 12 C5 T300 O1\r\n");
}

TEST_CASE("memcached: an entry's time is never one that the server takes for a date") {
  using enum command::kind;
  CHECK_EQ(head_of({.what = fill, .key = "a", .token = 1}), "ms a 0 C1 O0\r\n");
  CHECK_EQ(head_of({.what = fill, .key = "a", .token = 1, .seconds = 2'592'000}),
           "ms a 0 C1 T2592000 O0\r\n");
  CHECK_EQ(head_of({.what = fill, .key = "a", .token = 1, .seconds = 2'592'001}),
           "ms a 0 C1 T2592000 O0\r\n");
}

TEST_CASE("memcached: the longest command fits its room") {
  const std::string key(memcached::most_key, 'k');
  const std::string head = head_of({.what = command::kind::fill,
                                    .key = key,
                                    .number = 0xffff'ffff,
                                    .token = UINT64_MAX,
                                    .value_size = 0xffff'ffff,
                                    .seconds = 0xffff'ffff});
  CHECK_EQ(head, "ms " + key + " 4294967295 C18446744073709551615 T2592000 O4294967295\r\n");
}

TEST_CASE("memcached: a key is 1 to 250 bytes without blanks and control characters") {
  CHECK(memcached::good_key("a"));
  CHECK(memcached::good_key("session:4f1c!~"));
  CHECK(memcached::good_key("\xc3\xa9t\xc3\xa9"));
  CHECK(memcached::good_key(std::string(250, 'k')));
  CHECK(!memcached::good_key(std::string(251, 'k')));
  CHECK(!memcached::good_key(""));
  for (int byte = 0; byte < 256; ++byte) {
    std::string key = "a?b";
    key[1] = static_cast<char>(byte);
    CHECK_EQ(memcached::good_key(key), byte > 0x20 && byte != 0x7f);
  }
}

TEST_CASE("memcached: each answer is read as what it is") {
  CHECK(same(read("VA 5 O7\r\nhello\r\nHD"), {kind::value, 16, 7, "hello"}));
  CHECK(same(read("VA 0 O7\r\n\r\n"), {kind::value, 11, 7, ""}));
  CHECK(same(read("VA 2 O7\r\n\r\n\r\n"), {kind::value, 13, 7, "\r\n"}));
  CHECK(same(read("HD O7\r\n"), {kind::done, 7, 7, ""}));
  CHECK(same(read("HD\r\n"), {kind::done, 4, {}, ""}));
  CHECK(same(read("NF O7\r\n"), {kind::not_found, 7, 7, ""}));
  CHECK(same(read("NS O7\r\n"), {kind::not_kept, 7, 7, ""}));
  CHECK(same(read("EX O7\r\n"), {kind::not_kept, 7, 7, ""}));
  CHECK(same(read("EN\r\nVA"), {kind::missing, 4, {}, ""}));
  CHECK(same(read("EN klamp O7\r\n"), {kind::missing, 13, 7, "", 0, "lamp"}));
  CHECK(same(read("VA 1 klamp O7\r\nv\r\n"), {kind::value, 18, 7, "v", 0, "lamp"}));
  CHECK(same(read("ERROR Too many open connections\r\n"), {kind::crowded, 33, {}, ""}));
  CHECK(same(read("MN\r\n"), {kind::alive, 4, {}, ""}));
  CHECK(same(read("SERVER_ERROR out of memory O3\r\n"), {kind::refused, 31, {}, ""}));
  CHECK(same(read("SERVER_ERROR\r\n"), {kind::refused, 14, {}, ""}));
}

TEST_CASE("memcached: flags that another program's use of an entry causes are passed over") {
  CHECK(same(read("VA 1 W O7 X\r\nv\r\n"), {kind::value, 16, 7, "v"}));
}

TEST_CASE("memcached: an entry that waits for its value is a place for the first, and none else") {
  CHECK(same(read("VA 0 ka c9 O7 W\r\n\r\n"), {kind::place, 19, 7, "", 9, "a"}));
  CHECK(same(read("VA 0 ka c18446744073709551615 O7 W\r\n\r\n"),
             {kind::place, 38, 7, "", UINT64_MAX, "a"}));
  CHECK(same(read("VA 0 ka c9 O7 Z\r\n\r\n"), {kind::missing, 19, 7, "", 0, "a"}));
  CHECK(same(read("VA 0 ka O7 W\r\n\r\n"), {kind::missing, 16, 7, "", 0, "a"})); // no token
  CHECK(same(read("VA 0 ka c9 O7\r\n\r\n"), {kind::value, 17, 7, "", 0, "a"}));
}

TEST_CASE("memcached: a value over the most is told with its size, and none of it is waited for") {
  CHECK(same(read("VA 1000 O7\r\n"), {kind::more, 1014, {}, ""}));
  CHECK(same(read("VA 1001 O7\r\n"), {kind::too_large, 1015, 7, ""}));
  CHECK(same(read("VA 1073741824 O7\r\n"), {kind::too_large, 1'073'741'844U, 7, ""}));
}

TEST_CASE("memcached: what is no answer is broken") {
  for (const std::string_view text : {"ERROR\r\n",
                                      "CLIENT_ERROR bad command line format\r\n",
                                      "\r\n",
                                      "\n",
                                      "HD\n",
                                      "HD O7\n",
                                      "HDO7\r\n",
                                      "hd\r\n",
                                      "VA\r\n",
                                      "VA O7\r\n",
                                      "VA -1 O7\r\n",
                                      "VA +1 O7\r\n",
                                      "VA 0x1 O7\r\n",
                                      "VA 1073741825 O7\r\n", // no server can be told to take it
                                      "VA 4294967295 O7\r\n",
                                      "VA 4294967296 O7\r\n",
                                      "VA 0 c1 c1 O7 W\r\n\r\n",
                                      "VA 0 c O7 W\r\n\r\n",
                                      "VA 0 c18446744073709551616 O7 W\r\n\r\n",
                                      "VA 1 ka kb O7\r\nv\r\n",
                                      "ERROR Too many\r\n",
                                      "ERROR Too many open connections \r\n",
                                      "VA  1 O7\r\nv\r\n",
                                      "HD O\r\n",
                                      "HD Ox\r\n",
                                      "HD O7 O7\r\n",
                                      "HD O4294967296\r\n",
                                      " HD\r\n",
                                      "VA 1 O7\r\nvv\r\n",
                                      "VA 1 O7\r\nv\n\n",
                                      "VA 1 O7\r\nv\rx",
                                      "STORED\r\n",
                                      "HTTP/1.1 400 Bad Request\r\n",
                                      "SERVER_ERRORS\r\n"}) {
    CHECK_EQ(kind_of(text), kind::broken);
    CHECK_EQ(plain::read(std::string(text), most_value).what, kind::broken);
  }
}

TEST_CASE("memcached: a line without an end is broken at the longest that is read") {
  const std::string start = "SERVER_ERROR ";
  const std::string fits = start + std::string(memcached::most_line - 2 - start.size(), 'x');
  CHECK_EQ(kind_of(fits + "\r\n"), kind::refused);
  CHECK_EQ(kind_of(fits + "\r"), kind::more);
  CHECK_EQ(kind_of(fits + "x"), kind::more);
  CHECK_EQ(kind_of(fits + "xx"), kind::broken);
  CHECK_EQ(kind_of(fits + "x\r\n"), kind::broken);
}

TEST_CASE("memcached: random answers are read as the plain reader reads them, cut anywhere") {
  random::seeded_source dice(20261229);
  constexpr std::array<std::string_view, 14> heads{"VA 0 kab c7 O7 W",
                                                   "VA",
                                                   "VA",
                                                   "VA",
                                                   "HD",
                                                   "EN",
                                                   "NF",
                                                   "NS",
                                                   "EX",
                                                   "MN",
                                                   "HDD",
                                                   "SERVER_ERROR",
                                                   "ERROR Too many open connections",
                                                   "V"};
  constexpr std::array<std::string_view, 19> words{
      "O7", "O0", "O4294967295", "O4294967296", "O007", "X", "",  "O", "t30", "O1O2",
      "\t", "c1", "c2",          "c",           "W",    "W", "Z", "k", "kab"};
  constexpr std::array<std::string_view, 7> ends{"\r\n", "\r\n", "\r\n",  "\r\n",
                                                 "\n",   "\r",   "\r\r\n"};
  std::array<std::size_t, static_cast<std::size_t>(kind::broken) + 1> seen{};
  for (int round = 0; round < 20'000; ++round) {
    std::array<std::byte, 32> drawn;
    REQUIRE(dice.fill(drawn));
    std::size_t at = 0;
    const auto roll = [&](std::size_t sides) {
      return static_cast<std::size_t>(drawn[at++]) % sides;
    };
    std::string text(heads[roll(heads.size())]);
    std::size_t length = roll(9);
    const bool bare = text.contains(' ') && roll(2) == 0;
    if (bare)
      length = 0;
    else if (roll(16) != 0)
      text += " " + (roll(12) == 0 ? "1001" : std::to_string(length));
    for (std::size_t count = bare ? 0 : roll(5); count != 0; --count)
      text += " " + std::string(words[roll(words.size())]);
    text += ends[roll(ends.size())];
    for (std::size_t i = 0; i < length; ++i)
      text += "\r\nO v"[roll(5)];
    text += ends[roll(ends.size())];
    if (roll(8) == 0)
      text[roll(8) % text.size()] = static_cast<char>(drawn[at++]);
    for (std::size_t cut = 0; cut <= text.size(); ++cut) {
      const auto got = read(text.substr(0, cut));
      const auto want = plain::read(text.substr(0, cut), most_value);
      ++seen[static_cast<std::size_t>(got.what)];
      if (!same(got, want)) {
        CHECK_EQ(text.substr(0, cut), "read in the same way");
        return;
      }
    }
  }
  for (const std::size_t count : seen)
    CHECK(count > 100); // each kind of answer was there
}
