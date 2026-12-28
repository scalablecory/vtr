// Content locked under a key, with nothing left to choose (decision 0242 item 2): only the key
// opens it, only under the name that it was locked with, and only if no bit has changed.
//
//   const crypto::box mine(key, chance);
//   const auto locked = mine.lock({.name = "letter.txt", .content = "We meet at 8."});
//   if (const auto letter = mine.open("letter.txt", locked)) ...
//
// The box is ChaCha20-Poly1305 (RFC 8439): a nonce of 12 bytes, new from `chance` for each box,
// the content, and the tag of 16 bytes. Any library with that cipher opens it. The name is the
// associated data: it is not in the box, and it is no secret.
//
// The two are named where they are given: in the other order the content would be in no box, and
// gone with the program's copy of it.
//
// Somebody who knows two keys can make a box that opens under both, with a content for each. So a
// box does not show which key was meant; a file of passphrase_box opens under one passphrase only.
//
// One key is good for 2^32 boxes, in all its life. The chance that two of them had the same nonce
// is then one in 2^33, and such a pair gives both contents away. The box does not count them.
//
// What it does not hide: how long the content is, and that a box is an old one. Somebody who
// can write to the disk can put yesterday's box in the place of today's.
//
// lock and open are in one piece, so the whole content is in memory. The forms that return a
// vector take it from the general heap, and are left out where the standard library has no
// std::vector. The forms with `room` allocate nothing. Nothing erases the content that open
// gives; crypto::wipe does.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#if __STDC_HOSTED__
#include <vector>
#endif
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/input.hpp>
#include <vtr/crypto/key.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/predictable.hpp>

namespace vtr::crypto {

namespace detail {
// Takes the place in front of `to_lock`'s two, so that they cannot be given without their names:
// nothing becomes one, not even {}.
struct by_name_only {
  explicit by_name_only() = default;
};
// An input that must be given.
class needed_input : public input {
public:
  using input::input;
  needed_input() = delete;
  needed_input(const input& bytes) noexcept : input(bytes) {}
};
} // namespace detail

// What to lock, and the name that opens it: `{.name = "letter.txt", .content = text}`. It looks at
// the caller's bytes, as `input` does, so it is written in the call: `lock` takes none that was
// kept, whose bytes may be gone.
struct to_lock {
  detail::by_name_only names_please{};
  detail::needed_input name;
  detail::needed_input content;
};

// The header comment. Copies are the same box. Const calls may run at the same time when the
// source allows it.
class box {
public:
  using cipher = chacha20_poly1305;
  using key = basic_key<box, cipher::key_size>;
  // How much longer a box is than its content.
  static constexpr std::size_t overhead = cipher::nonce_size + cipher::tag_size;

  // `chance` gives the nonces, and must outlive the box. A source that repeats itself does not
  // compile (random::predictable_source).
  template <random::entropy_source E>
  box(const key& kept, E& chance) noexcept : cipher_(kept.view()), chance_(chance) {
    random::refuse_predictable<E>();
  }

#if __STDC_HOSTED__
  // The box, `overhead` bytes longer than the content. Throws: `io_failure`
  // (`error::entropy_failure`) when `chance` cannot deliver, `invalid_argument` for content
  // over 256 GiB, and std::bad_alloc.
  [[nodiscard]] std::vector<std::byte> lock(to_lock&& what) const {
    std::vector<std::byte> out(size_for(what.content));
    (void)lock(out, static_cast<to_lock&&>(what));
    return out;
  }
  // The content. Nothing when `locked` is no box of this key and name, or was changed; not
  // which. Throws: std::bad_alloc.
  [[nodiscard]] std::optional<std::vector<std::byte>> open(input name, input locked) const {
    if (locked.size() < overhead)
      return std::nullopt;
    std::vector<std::byte> out(locked.size() - overhead);
    if (!open(out, name, locked))
      return std::nullopt;
    return out;
  }
#endif

  // The same into `room`; returns the filled part, at its beginning. The content may lie in
  // `room`, anywhere. Throws, with `room` unchanged: `io_failure` and `invalid_argument` as
  // above, `out_of_space` when `room` is too small, and `invalid_argument` when the name lies
  // where the box goes.
  [[nodiscard]] std::span<std::byte> lock(std::span<std::byte> room, to_lock&& what) const;
  // The same into `room`; returns the filled part, at its beginning. The box may lie in `room`,
  // anywhere. `room` is unchanged unless the content is good. Throws, with `room` unchanged:
  // `out_of_space` when it is too small, and `invalid_argument` when the name lies where the
  // content goes.
  [[nodiscard]] std::optional<std::span<std::byte>> open(std::span<std::byte> room, input name,
                                                         input locked) const;

  // For basic_key: anything but zeros.
  [[nodiscard]] static bool is_key(std::span<const std::byte, cipher::key_size> bytes) noexcept {
    return detail::any_set(bytes);
  }

private:
  // The size of its box. Throws: `invalid_argument` for more than the cipher takes.
  static std::size_t size_for(input content);

  cipher cipher_;
  random::entropy_ref chance_;
};

} // namespace vtr::crypto
