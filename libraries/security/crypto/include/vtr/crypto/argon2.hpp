// Argon2id (RFC 9106, version 0x13): a key from a passphrase, made slow and hungry for memory on
// purpose, so that whoever tries a list of words pays the same for each of them.
//
// To lock a file with a passphrase take passphrase_box.hpp, which does all that is here and
// keeps the salt and the cost with the file. This is the function below it:
//
//   constexpr auto cost = crypto::argon2_cost::half_a_second();
//   std::vector<crypto::argon2_block> memory(cost.blocks());
//   crypto::argon2id(key, passphrase, salt, cost, memory);
//
// Nothing is allocated here: the memory is the caller's, a passphrase's worth of it at a time,
// and it is wiped before the call returns. `salt` is no secret; it is drawn once for each
// passphrase and kept, so that two people with the same one have different keys. Whoever keeps
// a result must keep the cost as well: another cost gives another key.
//
// What its time tells: in the first half of the first pass the places in memory do not depend
// on the passphrase, and after it they do (that is what the "id" stands for). Somebody who runs
// programs on the same processor may learn something from the second part, of the words and the
// salt together. Every other step is free of branches and places that depend on a secret.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/input.hpp>

namespace vtr::crypto {

// The unit of Argon2's memory: 1 KiB.
struct argon2_block {
  std::uint64_t words[128];
};

// What one key costs, to its owner and to whoever tries words. The named ones are for people who
// do not want to choose. Their times are rough, from one desktop of 2020 (AMD Ryzen 9 5950X)
// while it did other work too; a slower computer takes several times as long.
struct argon2_cost {
  std::uint32_t memory_kib; // RFC 9106's m, from 8 * lanes
  std::uint32_t passes;     // its t, from 1: how often the memory is gone through
  // Its p, 1 to 2^24 - 1. They are computed one after the other here, so more than one makes
  // nothing faster; it is for a result that another program made with more.
  std::uint32_t lanes = 1;

  // For a small computer or an old one: 19 MiB, twice through (0.03 s there). The weakest of the
  // three: ask for longer passphrases with it.
  static constexpr argon2_cost small_machine() noexcept { return {19 * 1024, 2}; }
  // For a person who waits while a file is opened: 256 MiB, three times through
  // (0.6 to 0.9 s there).
  static constexpr argon2_cost half_a_second() noexcept { return {256 * 1024, 3}; }
  // For what lies on somebody else's disk for years and is opened now and then: 1 GiB, four
  // times through (3 to 4 s there).
  static constexpr argon2_cost few_seconds() noexcept { return {1024 * 1024, 4}; }

  // Whether RFC 9106 (3.1) allows it.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return passes >= 1 && lanes >= 1 && lanes < (1u << 24) && memory_kib / 8 >= lanes;
  }
  // Whether it is enough for words that a person chose: 7 MiB, and 35 MiB gone through, which is
  // the least that OWASP's list for passwords has (7 MiB five times, 19 MiB twice, 46 MiB once).
  [[nodiscard]] constexpr bool enough() const noexcept {
    return valid() && memory_kib >= 7 * 1024 && std::uint64_t(memory_kib) * passes >= 35 * 1024;
  }
  // How many blocks argon2id needs: the RFC's, and four to work in. 0 for no valid cost.
  [[nodiscard]] constexpr std::uint64_t blocks() const noexcept {
    if (!valid())
      return 0;
    return std::uint64_t(memory_kib) / (4 * lanes) * (4 * lanes) + work_blocks;
  }
  [[nodiscard]] constexpr std::uint64_t bytes() const noexcept {
    return blocks() * sizeof(argon2_block);
  }
  // KiB gone through in all, to which the time is roughly proportional. A lane takes as long to
  // begin and to end as some 32 KiB.
  [[nodiscard]] constexpr std::uint64_t work_kib() const noexcept {
    return std::uint64_t(memory_kib) * passes + std::uint64_t(lanes) * lane_kib;
  }

  static constexpr std::uint32_t work_blocks = 4;
  static constexpr std::uint32_t lane_kib = 32;
  friend constexpr bool operator==(const argon2_cost&, const argon2_cost&) noexcept = default;
};

// Fills `out` with Argon2id's result for these words, salt and cost. `pepper` is RFC 9106's
// secret value K and `associated` its X, both mostly empty. The result for a longer `out` does
// not begin with that for a shorter one. `memory` holds anything before and zeros after, and
// nothing else may lie in it.
// Throws, with `out` unchanged: `invalid_argument` for a cost that is not valid(), an `out` of
// fewer than 4 bytes, a salt of fewer than 8, or 4 GiB and more of anything; `out_of_space`
// when `memory` has fewer than cost.blocks().
void argon2id(std::span<std::byte> out, input passphrase, input salt, const argon2_cost& cost,
              std::span<argon2_block> memory, input pepper = {}, input associated = {});

} // namespace vtr::crypto
