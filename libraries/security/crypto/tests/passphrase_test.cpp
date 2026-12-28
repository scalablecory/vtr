// crypto::passphrase_box: its file against one that other programs made, every changed bit and
// every length, what a file may cost at the bound, and the forms in the caller's memory.
#include "sources.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::argon2_block;
using crypto::argon2_cost;
using crypto::passphrase_box;
using why = crypto::passphrase_refusal;

namespace {

using bytes = std::vector<std::byte>;

constexpr std::string_view words = "correct horse", name = "notes", content = "We meet at 8.";
// An odd memory, so that the file holds what was asked for and not what is used.
constexpr argon2_cost cost{.memory_kib = 67, .passes = 2, .lanes = 2};
constexpr argon2_cost most{.memory_kib = 128, .passes = 2};

// Made with tools/crypto-vectors/argon2_model.py and pyca/cryptography 41.0.7. The salt is 1 to
// 16 and the nonce 17 to 28, as counting_source gives them.
bytes known_file() {
  const auto file = crypto::from_hex<77>(
      "7674726c6f636b31430000000200000002000000"
      "0102030405060708090a0b0c0d0e0f10"
      "1112131415161718191a1b1c023abf41ab50224c220caf64b47151582836bfc8ff6dd76830169f2ab7");
  return file ? bytes(file->begin(), file->end()) : bytes{};
}

// What `f` throws, as a letter: 'e' entropy_failure, 'p' empty_passphrase, 's' no space, 'i' an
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
    return e.is(crypto::error::empty_passphrase) ? 'p' : e.is(errc::invalid_argument) ? 'i' : '?';
  }
  return '-';
}

bool same(std::span<const std::byte> a, crypto::input b) { return std::ranges::equal(a, b.view()); }

void put32(bytes& file, std::size_t at, std::uint32_t value) {
  crypto::store_le32(&file[at], value);
}

} // namespace

TEST_CASE("passphrase: a file is what other programs make of the same words and salt") {
  auto chance = counting_source();
  const auto mine = passphrase_box::make(words, cost, chance);
  CHECK(mine.cost() == cost);
  const bytes file = mine.lock(name, content);
  CHECK(file.size() == content.size() + passphrase_box::overhead);
  CHECK(passphrase_box::overhead == 64);
  CHECK(same(file, known_file()));

  const auto opened = passphrase_box::open(words, name, known_file(), chance);
  REQUIRE(opened.has_value());
  CHECK(same(opened->content, content));
  CHECK(opened->box.cost() == cost);
}

TEST_CASE("passphrase: an opened box locks again, and the words open what it locked") {
  auto chance = counting_source();
  const bytes file = known_file();
  const auto opened = passphrase_box::open(words, name, file, chance, most);
  REQUIRE(opened.has_value());
  const bytes again = opened->box.lock("other", "");
  CHECK(same(std::span(again).first(36), std::span(file).first(36))); // the same salt and cost
  CHECK(!same(std::span(again).subspan(36, 12), std::span(file).subspan(36, 12))); // a new nonce
  const auto empty = passphrase_box::open(words, "other", again, chance, most);
  REQUIRE(empty.has_value());
  CHECK(empty->content.empty());
}

TEST_CASE("passphrase: two boxes of the same words have two salts and two keys") {
  auto chance = counting_source();
  const bytes a = passphrase_box::make(words, cost, chance).lock(name, content);
  const bytes b = passphrase_box::make(words, cost, chance).lock(name, content);
  CHECK(!same(std::span(a).subspan(20, 16), std::span(b).subspan(20, 16)));
  // b's content under a's salt.
  bytes mixed = b;
  std::ranges::copy(std::span(a).subspan(20, 16), mixed.begin() + 20);
  const auto opened = passphrase_box::open(words, name, mixed, chance, most);
  CHECK(!opened && opened.error().why == why::wrong_or_damaged);
}

TEST_CASE("passphrase: other words, another name and every changed bit keep it shut") {
  auto chance = counting_source();
  const bytes file = known_file();
  const auto refusal = [&](crypto::input w, crypto::input n, const bytes& f) {
    const auto opened = passphrase_box::open(w, n, f, chance, most);
    REQUIRE(!opened);
    return opened.error().why;
  };
  CHECK(refusal("correct horsf", name, file) == why::wrong_or_damaged);
  CHECK(refusal("correct horse ", name, file) == why::wrong_or_damaged);
  CHECK(refusal("", name, file) == why::wrong_or_damaged);
  CHECK(refusal(words, "note", file) == why::wrong_or_damaged);
  int costly = 0;
  for (std::size_t bit = 0; bit < 8 * file.size(); ++bit) {
    bytes changed = file;
    changed[bit / 8] ^= static_cast<std::byte>(1 << bit % 8);
    const why reason = refusal(words, name, changed);
    if (bit < 64)
      CHECK(reason == why::not_locked_so);
    else if (reason == why::too_costly)
      CHECK((++costly, bit < 128)); // the memory or the passes
    else
      CHECK(reason == why::wrong_or_damaged);
  }
  CHECK(costly > 40);
}

TEST_CASE("passphrase: a cut file and one with more behind it stay shut") {
  auto chance = counting_source();
  const bytes file = known_file();
  for (std::size_t size = 0; size <= file.size() + 1; ++size) {
    bytes part = file;
    part.resize(size);
    part.shrink_to_fit(); // so that a read behind it is seen
    const auto opened = passphrase_box::open(words, name, part, chance, most);
    if (size == file.size()) {
      CHECK(opened.has_value());
      continue;
    }
    REQUIRE(!opened);
    CHECK(opened.error().why == (size < 8 ? why::not_locked_so : why::wrong_or_damaged));
  }
}

TEST_CASE("passphrase: a file may cost what the caller allows, and not one KiB more") {
  auto chance = counting_source();
  constexpr argon2_cost bound{.memory_kib = 64, .passes = 3};
  const auto open = [&](argon2_cost asked, auto... allowed) {
    bytes file = known_file();
    put32(file, 8, asked.memory_kib);
    put32(file, 12, asked.passes);
    put32(file, 16, asked.lanes);
    const auto opened = passphrase_box::open(words, name, file, chance, allowed...);
    REQUIRE(!opened);
    if (opened.error().why == why::too_costly)
      CHECK(opened.error().asked == asked);
    return opened.error().why;
  };
  CHECK(open({64, 3, 1}, bound) == why::wrong_or_damaged);
  CHECK(open({68, 1, 1}, bound) == why::too_costly);
  CHECK(open({64, 4, 1}, bound) == why::too_costly);
  CHECK(open({16, 12, 1}, bound) == why::wrong_or_damaged); // less memory, as much work
  CHECK(open({16, 13, 1}, bound) == why::too_costly);

  // Without a bound of the caller's: the highest named cost, and 4 TiB for a hundred years.
  constexpr std::uint32_t all = std::numeric_limits<std::uint32_t>::max();
  constexpr argon2_cost named = argon2_cost::few_seconds();
  CHECK(open({named.memory_kib + 4, 1, 1}) == why::too_costly);
  CHECK(open({named.memory_kib, named.passes + 1, 1}) == why::too_costly);
  CHECK(open({all, all, 1}) == why::too_costly);
  CHECK(open({8, all, 1}) == why::too_costly); // 2^35 KiB of work, which 32 bits do not hold
  CHECK(open({1u << 31, 2, 1}) == why::too_costly);
  // What nobody can have locked it with is damage.
  CHECK(open({64, 0, 1}) == why::wrong_or_damaged);
  CHECK(open({64, 1, 0}) == why::wrong_or_damaged);
  CHECK(open({64, 1, 9}) == why::wrong_or_damaged);
  CHECK(open({all, 1, all}) == why::wrong_or_damaged);
  CHECK(thrown([&] { (void)open({64, 1, 1}, argon2_cost{0, 0, 0}); }) == 'i');
}

TEST_CASE("passphrase: no box without words, a cost and a salt") {
  auto chance = counting_source();
  CHECK(thrown([&] { (void)passphrase_box::make("", cost, chance); }) == 'p');
  CHECK(thrown([&] { (void)passphrase_box::make(words, {7, 1}, chance); }) == 'i');
  std::vector<argon2_block> memory(cost.blocks());
  const auto few = std::span(memory).first(memory.size() - 1);
  CHECK(thrown([&] { (void)passphrase_box::make(words, cost, chance, few); }) == 's');
  CHECK(chance.draws == 0);
  chance.good = 0;
  CHECK(thrown([&] { (void)passphrase_box::make(words, cost, chance); }) == 'e');
}

TEST_CASE("passphrase: in the caller's memory it is the same file, and nothing stays behind") {
  auto chance = counting_source();
  std::vector<argon2_block> memory(cost.blocks());
  const auto zeros = [&] {
    return std::ranges::all_of(std::as_bytes(std::span(memory)),
                               [](std::byte b) { return b == std::byte{}; });
  };
  const auto mine = passphrase_box::make(words, cost, chance, memory);
  CHECK(zeros());
  std::array<std::byte, 100> room{};
  const auto file = mine.lock(room, name, content);
  CHECK(file.data() == room.data());
  CHECK(same(file, known_file()));
  CHECK(room[file.size()] == std::byte{});

  std::array<std::byte, content.size()> back{};
  const auto opened = passphrase_box::open(back, words, name, file, chance, memory);
  REQUIRE(opened.has_value());
  CHECK(opened->content.data() == back.data());
  CHECK(same(opened->content, content));
  CHECK(zeros());
  CHECK(opened->box.lock(name, "x").size() == 65);

  // The bound on the memory is the memory, and on the work the caller's or the named one.
  const auto few = std::span(memory).first(memory.size() - 1);
  const auto short_of = passphrase_box::open(back, words, name, file, chance, few);
  REQUIRE(!short_of);
  CHECK(short_of.error().why == why::too_costly);
  CHECK(short_of.error().asked.blocks() == memory.size());
  const auto slow = passphrase_box::open(back, words, name, file, chance, memory, 133);
  CHECK(!slow && slow.error().why == why::too_costly);
  CHECK(passphrase_box::open(back, words, name, file, chance, memory, 134).has_value());
}

TEST_CASE("passphrase: content and file lie anywhere in the room") {
  auto chance = counting_source();
  std::vector<argon2_block> memory(cost.blocks());
  const auto mine = passphrase_box::make(words, cost, chance, memory);
  constexpr std::size_t whole = content.size() + passphrase_box::overhead;
  for (std::size_t at = 0; at + content.size() <= whole; ++at) {
    std::array<std::byte, whole> room{};
    std::ranges::copy(crypto::bytes_of(content), room.begin() + static_cast<std::ptrdiff_t>(at));
    const auto file = mine.lock(room, name, std::span(room).subspan(at, content.size()));
    REQUIRE(file.size() == whole);
    const bytes apart(file.begin(), file.end());
    // And back, with the file at the same distance from its content.
    std::array<std::byte, 2 * whole> back{};
    std::ranges::copy(apart, back.begin() + static_cast<std::ptrdiff_t>(at));
    const auto opened =
        passphrase_box::open(back, words, name, std::span(back).subspan(at, whole), chance, memory);
    REQUIRE(opened.has_value());
    CHECK(same(opened->content, content));
  }
}

TEST_CASE("passphrase: a room too small or with the name in it is refused, and unchanged") {
  auto chance = counting_source();
  std::vector<argon2_block> memory(cost.blocks());
  const auto mine = passphrase_box::make(words, cost, chance, memory);
  const bytes file = known_file();
  std::array<std::byte, 100> room{};
  constexpr std::size_t whole = content.size() + passphrase_box::overhead;
  for (const std::size_t size : {std::size_t{0}, std::size_t{35}, std::size_t{36}, whole - 1})
    CHECK(thrown([&] { (void)mine.lock(std::span(room).first(size), name, content); }) == 's');
  // The last byte of the header, the first of the box, the last of the box, and behind it.
  const auto in_room = [&](std::size_t at) { return std::span(room).subspan(at, 1); };
  for (const std::size_t at : {std::size_t{0}, std::size_t{35}, std::size_t{36}, whole - 1})
    CHECK(thrown([&] { (void)mine.lock(room, in_room(at), content); }) == 'i');
  chance.good = chance.draws;
  CHECK(thrown([&] { (void)mine.lock(room, name, content); }) == 'e');

  const auto open = [&](std::span<std::byte> to, crypto::input under) {
    return thrown([&] { (void)passphrase_box::open(to, words, under, file, chance, memory); });
  };
  CHECK(open(std::span(room).first(content.size() - 1), name) == 's');
  CHECK(open(room, in_room(content.size() - 1)) == 'i');
  CHECK(open(room, in_room(content.size())) == '-');
  CHECK(room == std::array<std::byte, 100>{});
  CHECK(!passphrase_box::open(room, "no", name, file, chance, memory));
  CHECK(room == std::array<std::byte, 100>{});
}

TEST_CASE("passphrase: each refusal has a text of its own") {
  const std::string_view a = describe(why::not_locked_so), b = describe(why::too_costly),
                         c = describe(why::wrong_or_damaged);
  CHECK(a != b);
  CHECK(b != c);
  CHECK(a != c);
  CHECK(b.contains("your own"));
  CHECK(c.contains("nobody can tell which"));
  CHECK(describe(static_cast<why>(9)) == std::string_view("unknown refusal"));
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("passphrase: neither the words nor what is made of them stays on the stack") {
  // By the same two programs as the file: the box's key, and Argon2id's H_0, with which words
  // can be tried without the memory.
  const auto key =
      crypto::from_hex<32>("2841043ddcd5d03ec59798706d54e20d80e340da9c62285259cebeb018398f20");
  const auto h0 =
      crypto::from_hex<64>("3d787bb7731a9a7e69572af1a6063462a5dabda7e49009ad00e54cfe61e621c1"
                           "68bd548f2145e3cc5322e9297b9e2fdedc7a4e64926c2f210025c9c213c72310");
  REQUIRE(key && h0);
  auto chance = counting_source();
  const bytes file = known_file();
  std::vector<argon2_block> memory(cost.blocks());
  std::array<std::byte, content.size()> back{};
  bool good = false;
  testing::own_stack stack;
  auto work = [&] {
    good = passphrase_box::open(back, words, name, file, chance, memory).has_value();
  };
  stack.run(work);
  CHECK(good);
  CHECK(!stack.holds(*key));
  CHECK(!stack.holds(*h0));
  CHECK(!stack.holds(std::span(*h0).first(32)));
  CHECK(!stack.holds(crypto::bytes_of(words)));
}
#endif
