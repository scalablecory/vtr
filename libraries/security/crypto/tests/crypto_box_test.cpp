// crypto::box: its format against RFC 8439's example, what it refuses, and the forms that
// work in the caller's room, with the input at every place in it.
#include "sources.hpp"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::box;

namespace {

using bytes = std::vector<std::byte>;

box::key key_of(int first) {
  bytes b(32);
  for (std::size_t i = 0; i < b.size(); ++i)
    b[i] = static_cast<std::byte>(static_cast<std::size_t>(first) + i);
  return box::key::from_bytes(b);
}

bytes pattern(std::size_t n) {
  bytes b(n);
  for (std::size_t i = 0; i < n; ++i)
    b[i] = static_cast<std::byte>(i * 7 + 1);
  return b;
}

bool same(std::span<const std::byte> a, std::span<const std::byte> b) {
  return std::ranges::equal(a, b);
}

// The kind and code that `f` throws, as a letter: 'e' entropy_failure, 's' no space, 'i' an
// invalid argument, '-' nothing, '?' anything else.
template <class F>
char thrown(F&& f) {
  try {
    f();
  } catch (const io_failure& e) {
    return e.is(crypto::error::entropy_failure) ? 'e' : '?';
  } catch (const out_of_space& e) {
    return e.is(errc::no_space) ? 's' : '?';
  } catch (const invalid_argument& e) {
    return e.is(errc::invalid_argument) ? 'i' : '?';
  }
  return '-';
}

} // namespace

// The lengths are written out so that the format cannot change unnoticed: kept boxes and
// other libraries depend on it.
TEST_CASE("box: a box is the nonce, then what RFC 8439 2.8.2 gives, tag last") {
  const auto name = crypto::from_hex<12>("50515253c0c1c2c3c4c5c6c7");
  const auto nonce = crypto::from_hex<12>("070000004041424344454647");
  const std::string_view content = "Ladies and Gentlemen of the class of '99: If I could offer you "
                                   "only one tip for the future, sunscreen would be it.";
  const auto expected =
      crypto::from_hex<142>("070000004041424344454647"
                            "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                            "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                            "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                            "3ff4def08e4b7a9de576d26586cec64b6116"
                            "1ae10b594f09e26a7e902ecbd0600691");
  REQUIRE(name && nonce && expected);
  scripted_source chance{.script = bytes(nonce->begin(), nonce->end())};
  const box b(key_of(0x80), chance);
  const bytes locked = b.lock({.name = *name, .content = content});
  CHECK(same(locked, *expected));
  const auto back = b.open(*name, *expected);
  REQUIRE(back);
  CHECK(crypto::as_text(*back) == content);
}

TEST_CASE("box: opens under its own key and name only, whole and unchanged") {
  auto chance = counting_source();
  const box mine(key_of(1), chance);
  bytes locked = mine.lock({.name = "letter.txt", .content = "We meet at 8."});
  CHECK(locked.size() == 13 + box::overhead);
  const auto letter = mine.open("letter.txt", locked);
  REQUIRE(letter);
  CHECK(crypto::as_text(*letter) == "We meet at 8.");

  CHECK(!mine.open("will.txt", locked));
  CHECK(!mine.open("", locked));
  CHECK(!box(key_of(2), chance).open("letter.txt", locked));
  for (std::size_t bit = 0; bit < 8 * locked.size(); ++bit) {
    locked[bit / 8] ^= std::byte{1} << (bit % 8);
    CHECK(!mine.open("letter.txt", locked));
    locked[bit / 8] ^= std::byte{1} << (bit % 8);
  }
  bytes room(13);
  for (std::size_t n = 0; n < locked.size(); ++n) {
    CHECK(!mine.open("letter.txt", std::span(locked).first(n)));
    CHECK(!mine.open(room, "letter.txt", std::span(locked).first(n)));
  }
  CHECK(mine.open("letter.txt", locked).has_value());
}

TEST_CASE("box: no content is content, and a box of nothing is none") {
  auto chance = counting_source();
  const box b(key_of(1), chance);
  const bytes locked = b.lock({.name = "empty", .content = ""});
  CHECK(locked.size() == box::overhead);
  const auto back = b.open("empty", locked);
  REQUIRE(back);
  CHECK(back->empty());
  CHECK(!b.open("empty", ""));
}

TEST_CASE("box: each box has a nonce of its own") {
  auto chance = counting_source();
  const box b(key_of(1), chance);
  const bytes one = b.lock({.name = "n", .content = "same"}),
              two = b.lock({.name = "n", .content = "same"});
  CHECK(chance.delivered == 24);
  CHECK(!same(std::span(one).first(12), std::span(two).first(12)));
  CHECK(!same(std::span(one).subspan(12), std::span(two).subspan(12)));
}

TEST_CASE("box: without random bytes there is no box, and the room is as it was") {
  auto chance = counting_source();
  chance.good = 1;
  const box b(key_of(1), chance);
  (void)b.lock({.name = "n", .content = "x"});
  CHECK(thrown([&] { (void)b.lock({.name = "n", .content = "x"}); }) == 'e');
  bytes room = pattern(40);
  CHECK(thrown([&] { (void)b.lock(room, {.name = "n", .content = std::span(room).first(9)}); }) ==
        'e');
  CHECK(same(room, pattern(40)));
  // Opening needs none.
  auto good = counting_source();
  CHECK(b.open("n", box(key_of(1), good).lock({.name = "n", .content = "x"})).has_value());
}

TEST_CASE("box: content over the cipher's limit is refused before anything is read") {
  if constexpr (std::numeric_limits<std::size_t>::max() > box::cipher::max_message) {
    auto chance = counting_source();
    const box b(key_of(1), chance);
    std::byte one{};
    // A length that nobody looks behind.
    const std::span<const std::byte> huge(&one, std::size_t{box::cipher::max_message} + 1);
    CHECK(thrown([&] { (void)b.lock({.name = "n", .content = huge}); }) == 'i');
    CHECK(thrown([&] { (void)b.lock({}, {.name = "n", .content = huge}); }) == 'i');
    CHECK(chance.draws == 0);
  }
}

TEST_CASE("box: locks content from every place in the room, and outside it") {
  constexpr std::size_t size = 150, room_size = size + box::overhead + 20;
  auto chance = counting_source();
  const box b(key_of(1), chance);
  const bytes content = pattern(size);
  for (std::size_t at = 0; at + size <= room_size; ++at) {
    bytes room(room_size, std::byte{0xee});
    std::ranges::copy(content, room.begin() + static_cast<std::ptrdiff_t>(at));
    const bytes before = room;
    const auto locked = b.lock(room, {.name = "n", .content = std::span(room).subspan(at, size)});
    CHECK(locked.data() == room.data());
    CHECK(locked.size() == size + box::overhead);
    CHECK(same(std::span(room).subspan(locked.size()), std::span(before).subspan(locked.size())));
    const auto back = b.open("n", locked);
    REQUIRE(back);
    CHECK(same(*back, content));
  }
  bytes room(size + box::overhead);
  const auto back = b.open("n", b.lock(room, {.name = "n", .content = content}));
  REQUIRE(back);
  CHECK(same(*back, content));
}

TEST_CASE("box: opens a box from every place in the room, and outside it") {
  constexpr std::size_t size = 150, box_size = size + box::overhead, room_size = box_size + 20;
  auto chance = counting_source();
  const box b(key_of(1), chance);
  const bytes content = pattern(size);
  const bytes locked = b.lock({.name = "n", .content = content});
  for (std::size_t at = 0; at + box_size <= room_size; ++at) {
    bytes room(room_size, std::byte{0xee});
    std::ranges::copy(locked, room.begin() + static_cast<std::ptrdiff_t>(at));
    const bytes before = room;
    const auto inside = std::span(room).subspan(at, box_size);
    CHECK(!b.open(room, "other", inside));
    CHECK(same(room, before));
    const auto opened = b.open(room, "n", inside);
    REQUIRE(opened);
    CHECK(opened->data() == room.data());
    CHECK(same(*opened, content));
    CHECK(same(std::span(room).subspan(size), std::span(before).subspan(size)));
  }
  bytes room(size);
  const auto opened = b.open(room, "n", locked);
  REQUIRE(opened);
  CHECK(same(*opened, content));
}

TEST_CASE("box: a room one byte too small, or with the name in it, throws and stays") {
  auto chance = counting_source();
  const box b(key_of(1), chance);
  const bytes content = pattern(30);
  const bytes locked = b.lock({.name = "n", .content = content});
  const bytes before = pattern(80);
  bytes room = before;
  const std::span<std::byte> all(room);

  CHECK(thrown([&] { (void)b.lock(all.first(57), {.name = "n", .content = content}); }) == 's');
  CHECK(thrown([&] { (void)b.open(all.first(29), "n", locked); }) == 's');
  // The box fills 58 bytes and the content 30: the name may lie behind them.
  CHECK(thrown([&] { (void)b.lock(all, {.name = all.subspan(57, 4), .content = content}); }) ==
        'i');
  CHECK(thrown([&] { (void)b.open(all, all.subspan(29, 4), locked); }) == 'i');
  CHECK(same(room, before));

  const auto name = all.subspan(58, 4);
  const auto out = b.lock(all, {.name = name, .content = content});
  CHECK(b.open(name, out).has_value());
}

TEST_CASE("box: a copy is the same box") {
  auto chance = counting_source();
  const std::optional<box> first(std::in_place, key_of(1), chance);
  const box second = *first;
  CHECK(second.open("n", first->lock({.name = "n", .content = "x"})).has_value());
}
