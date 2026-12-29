// The endpoint's index of connection IDs, against a plain list of what was put in.
#include <algorithm>
#include <random>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/quic/detail/id_table.hpp>
#include <vtr/testing/testing.hpp>

using vtr::quic::detail::id_table;
using vtr::refused_frames::refuse_nth;

namespace {

struct entry {
  std::uint32_t hash, number;
  bool operator==(const entry&) const = default;
};

// All numbers that the table has under `hash`, in no order.
std::vector<std::uint32_t> under(const id_table& table, std::uint32_t hash) {
  std::vector<std::uint32_t> out;
  (void)table.find(hash, [&](std::uint32_t number) {
    out.push_back(number);
    return false;
  });
  std::sort(out.begin(), out.end());
  return out;
}
std::vector<std::uint32_t> under(const std::vector<entry>& all, std::uint32_t hash) {
  std::vector<std::uint32_t> out;
  for (const entry& e : all)
    if (e.hash == hash)
      out.push_back(e.number);
  std::sort(out.begin(), out.end());
  return out;
}

// A life of `steps` steps with about `size` entries; `hash` draws the hashes.
template <class Hash>
void live(std::size_t size, int steps, std::mt19937_64& dice, Hash hash) {
  id_table table;
  std::vector<entry> plain;
  std::uint32_t next = 1;
  std::size_t most = 0;
  for (int i = 0; i < steps; ++i) {
    // It fills and empties by turns, so that it grows and gives back.
    const bool filling = (static_cast<std::size_t>(i) / (2 * size)) % 2 == 0;
    if (plain.empty() || (plain.size() < size && dice() % 8 < (filling ? 6u : 2u))) {
      const entry e{hash(), next++};
      REQUIRE(table.insert(e.hash, e.number));
      plain.push_back(e);
    } else {
      const std::size_t at = dice() % plain.size();
      table.erase(plain[at].hash, plain[at].number);
      plain[at] = plain.back();
      plain.pop_back();
    }
    most = std::max(most, table.bytes());
    REQUIRE(table.size() == plain.size());
    REQUIRE(table.in_order());
    const std::uint32_t asked = dice() % 2 != 0 && !plain.empty() ? plain.back().hash : hash();
    REQUIRE(under(table, asked) == under(plain, asked));
  }
  for (const entry& e : plain)
    REQUIRE(under(table, e.hash) == under(plain, e.hash));
  while (!plain.empty()) {
    table.erase(plain.back().hash, plain.back().number);
    plain.pop_back();
    REQUIRE(table.in_order());
  }
  CHECK_EQ(table.bytes(), 0u);
  CHECK(most >= size / 2 * 2 * 8); // it did grow
}

} // namespace

TEST_CASE("quic id table: it has what was put in and nothing else, growing and shrinking") {
  std::mt19937_64 dice(1);
  live(600, 12000, dice, [&] { return static_cast<std::uint32_t>(dice()); });
}

TEST_CASE("quic id table: hashes that are nearly all equal give long runs and right answers") {
  std::mt19937_64 dice(2);
  // Eight different ones at the front, in the middle and at the very end.
  live(24, 12000, dice, [&] {
    const auto drawn = static_cast<std::uint32_t>(dice() % 3);
    return dice() % 2 != 0 ? 0xffffffffu - drawn : dice() % 2 != 0 ? drawn : 0x80000000u + drawn;
  });
}

TEST_CASE("quic id table: a number is found only when the caller confirms it") {
  id_table table;
  CHECK_EQ(table.find(7, [](std::uint32_t) { return true; }), 0u); // empty
  REQUIRE(table.insert(7, 1) && table.insert(7, 2) && table.insert(8, 3));
  CHECK_EQ(table.find(7, [](std::uint32_t n) { return n == 2; }), 2u);
  CHECK_EQ(table.find(7, [](std::uint32_t n) { return n == 3; }), 0u);
  table.erase(7, 1);
  CHECK_EQ(table.find(7, [](std::uint32_t) { return true; }), 2u);
}

TEST_CASE("quic id table: more equal hashes at the end than there is room for are refused, and "
          "nothing is lost") {
  id_table table;
  std::uint32_t taken = 0;
  while (taken < 1000 && table.insert(0xffffffff, taken + 1))
    ++taken;
  CHECK(taken >= 16);
  CHECK(taken < 1000);
  CHECK(table.in_order());
  CHECK_EQ(under(table, 0xffffffff).size(), std::size_t{taken});
  CHECK(table.insert(1, 5000));
  CHECK_EQ(under(table, 1).size(), 1u);
  CHECK(table.bytes() < 100'000); // it did not grow without an end
}

TEST_CASE("quic id table: without memory to grow an entry is refused, the others stay, and it goes "
          "on when there is some") {
  id_table table;
  {
    const refuse_nth none(1, refuse_nth::every_later);
    CHECK(!table.insert(1, 1));
    CHECK_EQ(table.bytes(), 0u);
  }
  std::uint32_t count = 0;
  REQUIRE(table.insert(1 << 28, ++count));
  {
    refuse_nth none(1, refuse_nth::every_later);
    while (count < 1000 && table.insert((count + 1) << 26, count + 1))
      ++count;
    CHECK(none.refused() != 0);
    CHECK(count < 1000);
    CHECK_EQ(table.size(), std::size_t{count});
    CHECK(table.in_order());
  }
  CHECK(table.insert((count + 1) << 26, count + 1));
  CHECK_EQ(table.size(), std::size_t{count} + 1);
}

TEST_CASE("quic id table: without memory to shrink it stays large and right") {
  id_table table;
  for (std::uint32_t i = 1; i <= 100; ++i)
    REQUIRE(table.insert(i * 0x01234567u, i));
  const std::size_t large = table.bytes();
  refuse_nth none(1, refuse_nth::every_later);
  for (std::uint32_t i = 1; i < 100; ++i)
    table.erase(i * 0x01234567u, i);
  CHECK(none.refused() != 0);
  CHECK_EQ(table.bytes(), large);
  CHECK(table.in_order());
  CHECK_EQ(under(table, 100 * 0x01234567u).size(), 1u);
}
