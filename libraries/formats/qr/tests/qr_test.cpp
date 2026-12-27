// qr: the standard's worked examples (ISO/IEC 18004:2015 Annex I's error correction
// codewords, Annex C's format information, Annex D's version information), Table 7's byte
// capacities, the penalty rules one by one on symbols drawn by hand, the version chosen,
// a text too long, options refused, and a fixed text's symbol built at compile time.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/qr/qr.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace qr = vtr::qr;
namespace detail = vtr::qr::detail;

namespace {

// A version 1 symbol (21 x 21) all light, for drawing a rule's pattern by hand.
qr::symbol<1> blank() { return qr::symbol<1>(1, qr::ecc::low); }

// A checkerboard: no run past one module, no 2 x 2 block, half of it dark (and one more:
// 441 modules), so it scores nothing under any rule.
qr::symbol<1> checkerboard() {
  qr::symbol<1> s = blank();
  for (int y = 0; y < 21; ++y)
    for (int x = 0; x < 21; ++x)
      s.set(x, y, (x + y) % 2 == 0);
  return s;
}

} // namespace

TEST_CASE("qr: the error correction codewords of Annex I's example are the standard's") {
  // 01234567 at 1-M: its 16 data codewords and the 10 the standard gives after them.
  const std::uint8_t data[] = {0x10, 0x20, 0x0C, 0x56, 0x61, 0x80, 0xEC, 0x11,
                               0xEC, 0x11, 0xEC, 0x11, 0xEC, 0x11, 0xEC, 0x11};
  const std::uint8_t expected[] = {0xA5, 0x24, 0xD4, 0xC1, 0xED, 0x36, 0xC7, 0x87, 0x2C, 0x55};
  std::uint8_t ec[10] = {};
  detail::remainder(data, detail::generator(10), ec);
  for (std::size_t k = 0; k < 10; ++k)
    CHECK_EQ(ec[k], expected[k]);
}

TEST_CASE("qr: the format and version information are Annex C's and Annex D's examples") {
  // Level M (00) and mask 101: 100000011001110 once masked.
  CHECK_EQ(detail::format_bits(1, 5), 0b100000011001110u);
  // Version 7: 000111 110010010100.
  CHECK_EQ(detail::version_bits(7), 0b000111110010010100u);
  // Every level's two bits: L 01, M 00, Q 11, H 10, mask 0, unmasked by XOR again.
  CHECK_EQ((detail::format_bits(0, 0) ^ 0x5412u) >> 13, 0b01u);
  CHECK_EQ((detail::format_bits(2, 0) ^ 0x5412u) >> 13, 0b11u);
  CHECK_EQ((detail::format_bits(3, 0) ^ 0x5412u) >> 13, 0b10u);
}

TEST_CASE("qr: the byte capacities are Table 7's at the smallest and largest versions") {
  CHECK_EQ(qr::byte_capacity(1, qr::ecc::low), 17u);
  CHECK_EQ(qr::byte_capacity(1, qr::ecc::medium), 14u);
  CHECK_EQ(qr::byte_capacity(1, qr::ecc::quartile), 11u);
  CHECK_EQ(qr::byte_capacity(1, qr::ecc::high), 7u);
  CHECK_EQ(qr::byte_capacity(10, qr::ecc::medium), 213u); // the first 16-bit count
  CHECK_EQ(qr::byte_capacity(40, qr::ecc::low), 2953u);
  CHECK_EQ(qr::byte_capacity(40, qr::ecc::high), 1273u);
  CHECK_EQ(qr::version_for(0, qr::ecc::high), 1);
  CHECK_EQ(qr::version_for(2954, qr::ecc::low), 0);
}

TEST_CASE("qr: a text takes the smallest version that holds it, or min_version") {
  const std::optional<qr::symbol<5>> small = qr::encode<5>("http://vtr.local");
  REQUIRE(small.has_value());
  CHECK_EQ(small->version(), 2); // 16 bytes: past 1-M's 14
  CHECK_EQ(small->size(), 25);
  CHECK(small->level() == qr::ecc::medium);
  const std::optional<qr::symbol<5>> held = qr::encode<5>("http://vtr.local", {.min_version = 4});
  REQUIRE(held.has_value());
  CHECK_EQ(held->version(), 4);
  // 14 bytes fit 1-M; 15 do not.
  CHECK_EQ(qr::encode<5>("http://a.local")->version(), 1);
  CHECK_EQ(qr::encode<5>("http://ab.local")->version(), 2);
}

TEST_CASE("qr: a text past the largest version's capacity is no symbol") {
  // 2-M holds 26 bytes: 27 is past a symbol<2>, and 26 is not.
  CHECK(qr::encode<2>("abcdefghijklmnopqrstuvwxyz").has_value());
  CHECK(!qr::encode<2>("abcdefghijklmnopqrstuvwxyz0").has_value());
  CHECK(!qr::encode<2>("abcdefghijklmnopqrstuvwxyz", {.level = qr::ecc::high}).has_value());
  // Past 40-L's 2,953 bytes, the most any symbol holds (2,953 itself: qr_vectors_test).
  const std::vector<std::uint8_t> past(2954, 'a');
  CHECK(!qr::encode<40>(std::span<const std::uint8_t>(past), {.level = qr::ecc::low}));
}

TEST_CASE("qr: a given mask is the symbol's, and its format information names it") {
  for (int mask = 0; mask < 8; ++mask) {
    const std::optional<qr::symbol<1>> s = qr::encode<1>("vtr", {.mask = mask});
    REQUIRE(s.has_value());
    CHECK_EQ(s->mask(), mask);
    // The first copy's bits 12 to 10, read back at (8, 0..5) and (8, 7): bits 0 to 6.
    unsigned bits = 0;
    for (int k = 0; k <= 5; ++k)
      bits |= (s->dark(8, k) ? 1u : 0u) << k;
    bits |= (s->dark(8, 7) ? 1u : 0u) << 6;
    CHECK_EQ(bits, detail::format_bits(1, mask) & 0x7Fu);
  }
}

TEST_CASE("qr: options out of range panic") {
  CHECK(vtr::testing::panics([] { (void)qr::encode<2>("x", {.min_version = 0}); }));
  CHECK(vtr::testing::panics([] { (void)qr::encode<2>("x", {.min_version = 3}); }));
  CHECK(vtr::testing::panics([] { (void)qr::encode<2>("x", {.mask = 8}); }));
  CHECK(vtr::testing::panics([] { (void)qr::encode<2>("x", {.mask = -2}); }));
  CHECK(!vtr::testing::panics([] { (void)qr::encode<2>("x", {.min_version = 2, .mask = 7}); }));
}

TEST_CASE("qr: a symbol drawn by hand scores what each penalty rule says") {
  // Nothing: a checkerboard.
  CHECK_EQ(detail::penalty(checkerboard()), 0);
  // Rule 1: row 0 dark from x 0 to 6, a run of 7 (3 + 2); the columns it crosses get runs
  // of 2, no 2 x 2 block is whole (row 1 alternates), the dark share stays in its step.
  qr::symbol<1> run = checkerboard();
  for (int x = 0; x < 7; ++x)
    run.set(x, 0, true);
  CHECK_EQ(detail::penalty(run), detail::penalty_n1 + 2);
  // Rule 2: one dark 2 x 2 block at (10, 10); the runs of 3 it makes score nothing.
  qr::symbol<1> block = checkerboard();
  block.set(11, 10, true);
  block.set(10, 11, true);
  CHECK_EQ(detail::penalty(block), detail::penalty_n2);
}

TEST_CASE("qr: rule 3 counts a finder-like pattern once for each side with four light "
          "modules, the quiet zone included") {
  // 1011101 at the left edge of row 10 of a light symbol, light after it: the quiet zone
  // before it and the light after it each count.
  qr::symbol<1> edge = blank();
  const bool pattern[7] = {true, false, true, true, true, false, true};
  for (int x = 0; x < 7; ++x)
    edge.set(x, 10, pattern[x]);
  // The same after a dark module and three light ones: only the side after it counts.
  qr::symbol<1> mid = blank();
  mid.set(0, 10, true);
  for (int x = 0; x < 7; ++x)
    mid.set(x + 4, 10, pattern[x]);
  // Exactly four light modules on each side, between dark ones: both sides count (three:
  // `mid`'s side before it, which does not).
  qr::symbol<1> four = blank();
  four.set(0, 10, true);
  for (int x = 0; x < 7; ++x)
    four.set(x + 5, 10, pattern[x]);
  four.set(16, 10, true);
  // 1011011 is no pattern: its 3 must be three times the others.
  qr::symbol<1> none = blank();
  const bool other[7] = {true, false, true, true, false, true, true};
  for (int x = 0; x < 7; ++x)
    none.set(x + 7, 10, other[x]);
  // Twice the unit: 11 00 111111 00 11, light around it, counts as a pattern too.
  qr::symbol<1> wide = blank();
  const int wide_runs[5] = {2, 2, 6, 2, 2};
  for (int x = 0, run = 0; run < 5; x += wide_runs[run], ++run)
    for (int k = 0; k < wide_runs[run]; ++k)
      wide.set(x + k, 10, run % 2 == 0);
  // The rows' rule 1 scores: a light run of n >= 5 is 3 + (n - 5).
  const auto n1 = [](int n) { return n >= 5 ? 3 + (n - 5) : 0; };
  CHECK_EQ(detail::line_penalty(blank(), 10, true), n1(21));
  CHECK_EQ(detail::line_penalty(edge, 10, true), 2 * detail::penalty_n3 + n1(14));
  CHECK_EQ(detail::line_penalty(mid, 10, true), 1 * detail::penalty_n3 + n1(10));
  CHECK_EQ(detail::line_penalty(four, 10, true), 2 * detail::penalty_n3);
  CHECK_EQ(detail::line_penalty(none, 10, true), n1(7) + n1(7));
  CHECK_EQ(detail::line_penalty(wide, 10, true), 2 * detail::penalty_n3 + n1(6) + n1(7));
  // The same down a column.
  qr::symbol<1> column = blank();
  for (int y = 0; y < 7; ++y)
    column.set(10, y, pattern[y]);
  CHECK_EQ(detail::line_penalty(column, 10, false), 2 * detail::penalty_n3 + n1(14));
}

TEST_CASE("qr: rule 4 scores each whole 5 % step of dark modules off a half") {
  // The checkerboard: 221 of 441 dark, 50.1 %: no step.
  CHECK_EQ(detail::penalty(checkerboard()), 0);
  // All light: 0 %, off by 50 %: steps 9 (45 to 50 % off), with rules 1 and 2's scores.
  const int rules12 = 42 * (3 + 16) + 400 * 3;
  CHECK_EQ(detail::penalty(blank()), rules12 + 9 * detail::penalty_n4);
}

TEST_CASE("qr: a fixed text's symbol is built at compile time and is the run-time one") {
  constexpr const qr::symbol<2>& fixed = qr::fixed<"http://vtr.local">;
  static_assert(fixed.version() == 2);
  static_assert(sizeof(fixed) <= 3 + (25 * 25 + 7) / 8 + 1);
  const std::optional<qr::symbol<2>> now = qr::encode<2>("http://vtr.local");
  REQUIRE(now.has_value());
  CHECK_EQ(now->mask(), fixed.mask());
  for (int y = 0; y < 25; ++y)
    for (int x = 0; x < 25; ++x)
      CHECK_EQ(now->dark(x, y), fixed.dark(x, y));
  constexpr const auto& high = qr::fixed<"http://vtr.local", qr::ecc::high>;
  static_assert(high.version() == 3); // 16 bytes: past 2-H's 14
}

TEST_CASE("qr: a symbol type bounded at version 7 or at 6 encodes what the unbounded one does") {
  // Version 7 is the first with version information (7.10): a bound of 7 draws it, one of 6
  // none (its symbols have none to draw).
  const std::string_view seven =
      "http://[2001:db8:1111:2222:3333:4444:5555:6666]/vtr-local/0123456789/"
      "abcdefghijklmnopqrstuvwxyz";
  const std::string_view six = "http://[2001:db8:1111:2222:3333:4444:5555:6666]/";
  const auto bounded7 = qr::encode<7>(seven, {.level = qr::ecc::low, .min_version = 7});
  const auto unbounded7 = qr::encode(seven, {.level = qr::ecc::low, .min_version = 7});
  const auto bounded6 = qr::encode<6>(six, {.level = qr::ecc::low, .min_version = 6});
  const auto unbounded6 = qr::encode(six, {.level = qr::ecc::low, .min_version = 6});
  REQUIRE(bounded7.has_value());
  REQUIRE(unbounded7.has_value());
  REQUIRE(bounded6.has_value());
  REQUIRE(unbounded6.has_value());
  CHECK_EQ(bounded7->version(), 7);
  CHECK_EQ(bounded6->version(), 6);
  bool same7 = true, same6 = true;
  for (int y = 0; y < bounded7->size(); ++y)
    for (int x = 0; x < bounded7->size(); ++x)
      same7 = same7 && bounded7->dark(x, y) == unbounded7->dark(x, y);
  for (int y = 0; y < bounded6->size(); ++y)
    for (int x = 0; x < bounded6->size(); ++x)
      same6 = same6 && bounded6->dark(x, y) == unbounded6->dark(x, y);
  CHECK(same7);
  CHECK(same6);
}

TEST_CASE("qr: a symbol's modules view has its size and modules, whatever its bound; a default "
          "view is no symbol") {
  // Version 2 in a symbol bounded at 2 and at 3: one view type, the same modules.
  const auto small = qr::encode<2>("http://10.0.2.15", {.min_version = 2});
  const auto large = qr::encode<3>("http://10.0.2.15", {.min_version = 2});
  REQUIRE(small.has_value());
  REQUIRE(large.has_value());
  const qr::modules a = small->view(), b = large->view();
  CHECK_EQ(a.size(), 25);
  CHECK_EQ(b.size(), 25);
  int dark = 0;
  for (int y = 0; y < 25; ++y)
    for (int x = 0; x < 25; ++x) {
      CHECK_EQ(a.dark(x, y), small->dark(x, y));
      CHECK_EQ(b.dark(x, y), small->dark(x, y));
      dark += a.dark(x, y) ? 1 : 0;
    }
  CHECK(dark > 0);
  CHECK(dark < 25 * 25);
  CHECK_EQ(qr::modules{}.size(), 0);
}

TEST_CASE("qr: bytes and a string_view of the same text give one symbol") {
  const std::uint8_t bytes[] = {0x00, 0xFF, 0x80, 'a'};
  const std::optional<qr::symbol<1>> from_bytes =
      qr::encode<1>(std::span<const std::uint8_t>(bytes));
  const std::optional<qr::symbol<1>> from_text = qr::encode<1>(std::string_view("\x00\xff\x80"
                                                                                "a",
                                                                                4));
  REQUIRE(from_bytes.has_value());
  REQUIRE(from_text.has_value());
  for (int y = 0; y < 21; ++y)
    for (int x = 0; x < 21; ++x)
      CHECK_EQ(from_bytes->dark(x, y), from_text->dark(x, y));
}
