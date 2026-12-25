// Telling a predictable source of random bytes from one that is not, when a program compiles
// (decision 0242 item 7). A source says about itself that it gives the same bytes again,
// with a member `static constexpr bool predictable = true`; `seeded_source` does. What makes
// keys and nonces calls refuse_predictable, and does not compile for one. A test that means
// it writes so:
//
//   random::seeded_source seeded(7);
//   random::predictable_on_purpose chance(seeded);
//   const auto key = crypto::box::key::generate(chance);
//
// Not noticed: a source that does not say it, and one behind an entropy_ref, which hides what
// it refers to. crypto::hmac_drbg takes its source as an entropy_ref.
#pragma once

#include <cstddef>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::random {

// A source that says that it is predictable.
template <class E>
concept predictable_source = entropy_source<E> && requires { requires bool(E::predictable); };

// Compiles only for a source that is not predictable_source.
template <entropy_source E>
constexpr void refuse_predictable() noexcept {
  static_assert(!predictable_source<E>,
                "this source gives the same bytes again after a restart, so anybody can know the "
                "key or the nonce: take random::system_source, or for a test "
                "random::predictable_on_purpose");
}

// A predictable source for a test that wants the same keys each time, by a name that a reader
// notices. Refers to `source`, which must outlive it.
template <entropy_source E>
class predictable_on_purpose {
public:
  explicit predictable_on_purpose(E& source) noexcept : source_(&source) {}
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept(noexcept(source_->fill(out))) {
    return source_->fill(out);
  }

private:
  E* source_;
};

} // namespace vtr::random
