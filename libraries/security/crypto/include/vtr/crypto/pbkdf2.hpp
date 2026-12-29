// PBKDF2 with HMAC (RFC 8018 5.2) over any crypto::hash: a key from a password, for the
// protocols that name it, as SCRAM does (RFC 5802: its Hi is one block of this).
//
//   std::array<std::byte, 32> key;
//   crypto::pbkdf2<crypto::sha256>(key, password, salt, 4096);
//
// To keep a user's password take vtr/crypto/password.hpp, and for a key of the program's own
// vtr/crypto/passphrase_box.hpp: this one needs no memory, so whoever tries words on many
// graphics cards has an easy time.
//
// It takes as long as `rounds` says, and nothing else runs on its thread meanwhile. Who has
// other work to do takes one block in steps:
//
//   crypto::pbkdf2_block<crypto::sha256> block(password, salt, rounds);
//   while (!block.step(1000))
//     ... // something else
//   use(block.result());
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/input.hpp>

namespace vtr::crypto {

// One block of the key, of the hash's length, in steps. It keeps nothing of `password` and
// `salt` but what is derived from them, which is wiped when it dies.
template <hash H>
class pbkdf2_block {
public:
  // The block `number`, counted from 1, after `rounds` rounds. Both are at least 1 (asserted):
  // a number of rounds that a stranger names is looked at first, from above too.
  pbkdf2_block(input password, input salt, std::uint32_t rounds, std::uint32_t number = 1) noexcept
      : keyed_(password.view()), left_(rounds) {
    VTR_ASSERT(rounds > 0 && number > 0);
    hmac<H> first = keyed_;
    first.update(salt.view());
    const std::byte counter[4] = {
        static_cast<std::byte>(number >> 24), static_cast<std::byte>(number >> 16),
        static_cast<std::byte>(number >> 8), static_cast<std::byte>(number)};
    first.update(counter);
    assign_secret(last_, first.finish());
    sum_ = last_;
    --left_;
  }
  pbkdf2_block(const pbkdf2_block&) = delete;
  pbkdf2_block& operator=(const pbkdf2_block&) = delete;
  ~pbkdf2_block() {
    wipe(last_);
    wipe(sum_);
  }

  // Does up to `most` more rounds; whether all are done.
  bool step(std::uint32_t most) noexcept {
    for (std::uint32_t n = std::min(most, left_); n > 0; --n) {
      hmac<H> next = keyed_;
      next.update(last_);
      assign_secret(last_, next.finish());
      for (std::size_t i = 0; i < sum_.size(); ++i)
        sum_[i] ^= last_[i];
      --left_;
    }
    return left_ == 0;
  }

  // The block, once step() has said that all rounds are done (asserted). It lies in this object
  // and goes with it.
  [[nodiscard]] std::span<const std::byte, H::digest_size> result() const noexcept {
    VTR_ASSERT(left_ == 0);
    return sum_;
  }

private:
  hmac<H> keyed_;       // with the password as its key
  digest_of<H> last_{}; // of the round before
  digest_of<H> sum_{};  // of all rounds so far, by exclusive or
  std::uint32_t left_;  // rounds to do
};

// Fills `out`, of any length, with the key for `password` and `salt` after `rounds` rounds, at
// least 1 (asserted). A key longer than the hash costs the rounds again for each further block.
template <hash H>
void pbkdf2(std::span<std::byte> out, input password, input salt, std::uint32_t rounds) noexcept {
  for (std::uint32_t number = 1; !out.empty(); ++number) {
    pbkdf2_block<H> block(password, salt, rounds, number);
    block.step(rounds);
    const std::size_t part = std::min(out.size(), H::digest_size);
    std::copy_n(block.result().begin(), part, out.begin());
    out = out.subspan(part);
  }
}

} // namespace vtr::crypto
