// qr against an independent encoder: every version 1 to 40 at every level, at its whole
// byte capacity and at about half of it, and version 5-Q under each mask given, compared
// module for module (by digest) with python-qrcode's symbols (qr_vectors.hpp, written by
// make_vectors.py; tests/README.md says how), and the mask the penalty rules chose with
// the one it chose.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <vector>
#include <vtr/qr/qr.hpp>
#include <vtr/testing/testing.hpp>

#include "qr_vectors.hpp"

namespace qr = vtr::qr;

namespace {

// A vector's text: make_vectors.py's text_bytes.
std::vector<std::uint8_t> text_of(int version, qr::ecc level, std::size_t length) {
  std::uint64_t x =
      static_cast<std::uint64_t>(version) * 4 + static_cast<std::uint64_t>(level) + length * 977;
  std::vector<std::uint8_t> out;
  for (std::size_t k = 0; k < length; ++k) {
    x = (x * 1103515245u + 12345u) % (std::uint64_t{1} << 31);
    out.push_back(static_cast<std::uint8_t>((x >> 16) & 0xFF));
  }
  return out;
}

// FNV-1a 64 over the modules, a byte 0 or 1 each, row by row (make_vectors.py's digest).
template <int V>
std::uint64_t digest(const qr::symbol<V>& s) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (int y = 0; y < s.size(); ++y)
    for (int x = 0; x < s.size(); ++x) {
      h ^= s.dark(x, y) ? 1u : 0u;
      h *= 0x100000001b3ull;
    }
  return h;
}

std::optional<qr::symbol<40>> encoded(const qr_vector& v, int mask) {
  const std::vector<std::uint8_t> text = text_of(v.version, v.level, v.length);
  return qr::encode<40>(std::span<const std::uint8_t>(text),
                        {.level = v.level, .min_version = v.version, .mask = mask});
}

} // namespace

TEST_CASE("qr vectors: each version and level at its whole capacity and at half matches "
          "python-qrcode's symbol under the same mask") {
  int compared = 0;
  for (const qr_vector& v : qr_vectors) {
    const std::optional<qr::symbol<40>> s = encoded(v, v.mask);
    REQUIRE(s.has_value());
    CHECK_EQ(s->version(), v.version);
    CHECK_EQ(digest(*s), v.digest);
    ++compared;
  }
  CHECK_EQ(compared, 40 * 4 * 2 + 8);
}

TEST_CASE("qr vectors: the whole capacity is the most bytes a version holds") {
  for (const qr_vector& v : qr_vectors) {
    if (v.mask_given || v.length != qr::byte_capacity(v.version, v.level))
      continue;
    CHECK_EQ(qr::version_for(v.length, v.level), v.version);
    CHECK_EQ(qr::version_for(v.length + 1, v.level), v.version == 40 ? 0 : v.version + 1);
  }
}

TEST_CASE("qr vectors: the mask chosen is the one of the eight with the lowest penalty, the "
          "lower number on a tie") {
  int agree = 0;
  int total = 0;
  for (const qr_vector& v : qr_vectors) {
    if (v.mask_given || v.version > 10) // the larger versions take a second each, unoptimized
      continue;
    const std::optional<qr::symbol<40>> chosen = encoded(v, qr::chosen_mask);
    REQUIRE(chosen.has_value());
    int best = -1;
    int best_score = 0;
    for (int mask = 0; mask < 8; ++mask) {
      const int score = qr::detail::penalty(*encoded(v, mask));
      if (best < 0 || score < best_score) {
        best = mask;
        best_score = score;
      }
    }
    CHECK_EQ(chosen->mask(), best);
    CHECK_EQ(qr::detail::penalty(*chosen), best_score);
    ++total;
    agree += chosen->mask() == v.mask ? 1 : 0;
  }
  CHECK_EQ(total, 10 * 4 * 2);
  // python-qrcode reads rule 3 otherwise (tests/README.md): how often the two agree.
  std::printf("masks as python-qrcode chose them: %d of %d\n", agree, total);
}

TEST_CASE("qr vectors: the masks chosen on planes, as in a constant expression, are those "
          "chosen in place, as at run time") {
  int compared = 0;
  for (const qr_vector& v : qr_vectors) {
    if (v.mask_given || (v.version > 10 && v.version != 40))
      continue;
    // The symbol as placed, before a mask: mask 0's, mask 0 removed again.
    std::optional<qr::symbol<40>> placed = encoded(v, 0);
    REQUIRE(placed.has_value());
    qr::symbol<40> function(v.version, v.level);
    qr::symbol<40> scratch(v.version, v.level);
    const auto level = static_cast<unsigned>(qr::detail::level_index(v.level));
    qr::detail::draw_functions(scratch, function, level);
    qr::detail::apply_mask(*placed, function, 0);
    qr::symbol<40> in_place = *placed;
    CHECK_EQ(qr::detail::choose_mask_on_planes(*placed, function, level),
             qr::detail::choose_mask_in_place(in_place, function, level));
    // The mask removed again: every data module as placed (the format modules hold the last
    // mask's information, which encode draws over).
    int changed = 0;
    for (int y = 0; y < placed->size(); ++y)
      for (int x = 0; x < placed->size(); ++x)
        changed += !function.dark(x, y) && in_place.dark(x, y) != placed->dark(x, y) ? 1 : 0;
    CHECK_EQ(changed, 0);
    ++compared;
  }
  CHECK_EQ(compared, 11 * 4 * 2);
}
