// line_reader: the same lines, and the same refusals, however the bytes were cut.
#include "../fuzz/line_reference.hpp"

#include <vtr/buffer/line_reader.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>

using vtr::testing::lines_read;

static_assert(sizeof(vtr::line_reader) == sizeof(vtr::lease) + alignof(vtr::lease));

namespace {
std::span<const std::byte> bytes_of(std::string_view text) {
  return std::as_bytes(std::span(text));
}
} // namespace

// Every text of up to seven letters out of a letter, CR and LF, cut in every way, under every
// limit from 0 to 5, with an empty packet first.
TEST_CASE("lines: where the bytes were cut changes nothing") {
  long wrong = 0;
  long tried = 0;
  for (std::size_t length = 0, texts = 1; length <= 7; ++length, texts *= 3)
    for (std::size_t which = 0; which < texts; ++which) {
      std::string text;
      for (std::size_t i = 0, digits = which; i < length; ++i, digits /= 3)
        text += "a\r\n"[digits % 3];
      for (std::size_t limit = 0; limit <= 5; ++limit) {
        const lines_read right = vtr::testing::reference_lines(text, limit);
        for (unsigned cuts = 0; cuts < (1u << (length != 0 ? length - 1 : 0)); ++cuts, ++tried) {
          std::byte room[8];
          vtr::line_reader reader(vtr::lease::borrow(std::span(room, limit)));
          lines_read got;
          vtr::testing::feed(reader, "", got);
          for (std::size_t from = 0, at = 1; at <= length; ++at)
            if (at == length || ((cuts >> (at - 1)) & 1) != 0) {
              vtr::testing::feed(reader, std::string_view(text).substr(from, at - from), got);
              from = at;
            }
          vtr::testing::finish(reader, got);
          wrong += got != right;
        }
      }
    }
  CHECK_EQ(wrong, 0);
  CHECK(tried > 1'000'000);
}

TEST_CASE("lines: a line that lies whole in a packet is a view of it, and a cut one is not") {
  vtr::static_storage<16> room;
  vtr::line_reader reader(room.borrow());
  const std::string_view packet = "whole\r\ncut";
  auto rest = bytes_of(packet);
  const auto whole = reader.next(rest);
  REQUIRE(whole.has_value());
  CHECK(whole->data() == packet.data());
  CHECK_EQ(rest.size(), 3u);
  CHECK(!reader.next(rest));
  CHECK(rest.empty());
  CHECK_EQ(reader.unfinished(), "cut");

  auto more = bytes_of(" here\n");
  const auto cut = reader.next(more);
  REQUIRE(cut.has_value());
  CHECK_EQ(*cut, "cut here");
  CHECK(cut->data() == reinterpret_cast<const char*>(room.bytes));
  CHECK_EQ(reader.unfinished(), "");
}

TEST_CASE("lines: a lease's bytes are read, and not written") {
  std::byte storage[16];
  vtr::lease packet = vtr::lease::borrow(storage);
  packet.append("one\ntwo\nthr");
  vtr::static_storage<8> room;
  vtr::line_reader reader(room.borrow());
  auto rest = packet.bytes();
  CHECK_EQ(reader.next(rest).value_or("none"), "one");
  CHECK(rest.data() == storage + 4);
  CHECK_EQ(reader.next(rest).value_or("none"), "two");
  CHECK(!reader.next(rest));
  CHECK_EQ(rest.size(), 0u);
  CHECK_EQ(std::memcmp(storage, "one\ntwo\nthr", 11), 0);
}

TEST_CASE("lines: after a line that is too long nothing more is read") {
  vtr::static_storage<4> room;
  vtr::line_reader reader(room.borrow());
  auto fits = bytes_of("1234\n123\r\n");
  CHECK_EQ(reader.next(fits).value_or("none"), "1234");
  CHECK_EQ(reader.next(fits).value_or("none"), "123");
  auto rest = bytes_of("12345\nok\n");
  CHECK(!reader.next(rest));
  CHECK(reader.too_long());
  CHECK_EQ(rest.size(), 9u);
  auto later = bytes_of("ok\n");
  CHECK(!reader.next(later));
  CHECK_EQ(later.size(), 3u);
}

TEST_CASE("lines: whether a line ended with a line feed alone is told of each") {
  vtr::static_storage<8> room;
  vtr::line_reader reader(room.borrow());
  auto rest = bytes_of("a\r\nb\n\r\n\nc\r");
  for (const bool bare : {false, true, false, true}) {
    CHECK(reader.next(rest).has_value());
    CHECK_EQ(reader.bare_line_feed(), bare);
  }
  CHECK(!reader.next(rest));
  auto end = bytes_of("\n"); // the return came in the packet before
  CHECK_EQ(reader.next(end).value_or("none"), "c");
  CHECK(!reader.bare_line_feed());
}

TEST_CASE("lines: a reader without room says so, and refuses every line with a byte") {
  vtr::line_reader reader{vtr::lease()};
  CHECK(!reader);
  auto rest = bytes_of("\n\nx");
  CHECK_EQ(reader.next(rest).value_or("none"), "");
  CHECK_EQ(reader.next(rest).value_or("none"), "");
  CHECK(!reader.next(rest));
  CHECK(reader.too_long());

  vtr::static_storage<4> room;
  CHECK(static_cast<bool>(vtr::line_reader(room.borrow())));
}

TEST_CASE("lines: what the room held before is not part of the first line") {
  vtr::static_storage<8> room;
  vtr::lease used = room.borrow();
  used.append("old");
  vtr::line_reader reader(std::move(used));
  auto rest = bytes_of("new12345");
  CHECK(!reader.next(rest)); // all eight bytes are there for it
  CHECK_EQ(reader.unfinished(), "new12345");
}
