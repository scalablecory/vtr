// BLAKE2b (RFC 7693): a hash with a result of 1 to 64 bytes, and a MAC when it is given a key.
// Argon2id is made of it (argon2.hpp). Incremental, no allocation; the state is wiped when the
// object dies.
//
//   const auto digest = crypto::blake2b<32>::hash("abc");
//
//   crypto::blake2b<32> mac(key); // the tag of what follows
//   mac.update(message);
//   const bool good = crypto::equal(mac.finish(), sent); // never ==
//
// A shorter result is a hash of its own, not the beginning of a longer one. Message lengths are
// counted in 64 bits, not RFC 7693's 128; no caller reaches the end of them. The variants with a
// salt, a personal text or a tree are not here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/input.hpp>

namespace vtr::crypto {

namespace detail {
// BLAKE2b with a result size that is known only when the program runs: what blake2b<N> and
// Argon2's variable-length hash share.
class blake2b_state {
public:
  static constexpr std::size_t block_size = 128;
  static constexpr std::size_t max_size = 64; // of a result, and of a key

  // `size` is 1 to max_size.
  explicit blake2b_state(std::size_t size) noexcept : blake2b_state(size, {}) {}
  // `key` is at most max_size bytes; none for a hash without a key.
  blake2b_state(std::size_t size, std::span<const std::byte> key) noexcept;
  blake2b_state(const blake2b_state&) noexcept = default;
  blake2b_state& operator=(const blake2b_state&) noexcept = default;
  ~blake2b_state() { wipe_object(*this); }

  void update(std::span<const std::byte> in) noexcept;
  // The result's first out.size() bytes, which is the `size` that the constructor was given.
  void finish(std::span<std::byte> out) const noexcept;

private:
  std::uint64_t h_[8];
  std::uint64_t length_ = 0;       // bytes taken, a key's block among them
  std::size_t used_ = 0;           // of buffer_; a full one waits, for it may be the last block
  std::byte buffer_[block_size]{}; // zeros behind used_
};
} // namespace detail

// The hash with a result of `Digest` bytes, or the MAC when it is made with a key.
template <std::size_t Digest = 64>
class blake2b {
  static_assert(Digest >= 1 && Digest <= detail::blake2b_state::max_size,
                "BLAKE2b gives 1 to 64 bytes");

public:
  static constexpr std::size_t block_size = detail::blake2b_state::block_size;
  static constexpr std::size_t digest_size = Digest;
  static constexpr std::size_t max_key_size = detail::blake2b_state::max_size;
  using digest = std::array<std::byte, digest_size>;

  blake2b() noexcept : state_(Digest) {}
  // A MAC: only who has the key can make the result. Throws: `invalid_argument` for a key that
  // is empty, with which everybody can, or longer than max_key_size.
  explicit blake2b(std::span<const std::byte> key) : state_(Digest, checked(key)) {}

  void update(std::span<const std::byte> in) noexcept { state_.update(in); }
  // The result of everything updated so far; the object can continue.
  [[nodiscard]] digest finish() const noexcept {
    digest out;
    state_.finish(out);
    return out;
  }

  [[nodiscard]] static digest hash(std::span<const std::byte> in) noexcept {
    blake2b h;
    h.update(in);
    return h.finish();
  }
  template <text T>
  [[nodiscard]] static digest hash(const T& in) noexcept {
    return hash(bytes_of(in));
  }

private:
  static std::span<const std::byte> checked(std::span<const std::byte> key) {
    if (key.empty() || key.size() > max_key_size)
      raise<invalid_argument>(errc::invalid_argument);
    return key;
  }

  detail::blake2b_state state_;
};

static_assert(hash<blake2b<64>>);
static_assert(hash<blake2b<32>>);

} // namespace vtr::crypto
