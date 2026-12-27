// Finds objects by a hash of their names, in about log2(n) steps, without a block of memory that
// grows with them: the links are in the objects. Each step down reads the next bit of the hash
// (a digital search tree), so what strangers choose cannot make it deep while they do not know
// the hash's key (vtr/random/siphash.hpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::mdns {

// Whether two names of the DNS, or labels of them, are one: upper and lower case are (RFC 6762
// 16). It and the hash are a function each, for all who look something up.
[[gnu::noinline]] inline bool same_name(std::span<const std::uint8_t> first,
                                        std::span<const std::uint8_t> second) noexcept {
  if (first.size() != second.size())
    return false;
  for (std::size_t i = 0; i < first.size(); ++i)
    if (first[i] != second[i]) { // mostly they are written the same
      const unsigned letter = first[i] | 0x20u;
      if ((first[i] ^ second[i]) != 0x20 || letter < 'a' || letter > 'z')
        return false;
    }
  return true;
}
// The hash of a name, or a label, by which two that are one have the same. Of a name longer than
// 255 bytes, which the DNS has none of, that of its first 255.
[[gnu::noinline]] inline std::uint64_t name_hash(const random::key& key,
                                                 std::span<const std::uint8_t> name) noexcept {
  constexpr std::uint64_t each = 0x0101010101010101; // byte of a word
  std::uint64_t words[32];
  const std::size_t size = std::min(name.size(), sizeof words - 1);
  words[size / 8] = 0;
  std::memcpy(words, name.data(), size);
  // Not made any wider: a name has two or three words, and a copy is bytes in every image.
#ifdef __clang__
#pragma clang loop vectorize(disable) unroll(disable)
#endif
  for (std::size_t i = 0; i <= size / 8; ++i) {
    // The top bit of each byte that is an upper case letter: no byte carries into the next.
    const std::uint64_t low = words[i] & (each * 0x7f);
    const std::uint64_t from_a = low + each * (0x80 - 'A'), past_z = low + each * (0x7f - 'Z');
    words[i] += (from_a & ~past_z & ~words[i] & (each * 0x80)) >> 2;
  }
  return random::siphash13(key, std::as_bytes(std::span(words)).first(size));
}

// The place of an object in a hash_tree. It stays where it is while it is in one, and leaves
// before it is destroyed.
struct hash_node {
  hash_node() noexcept = default;
  hash_node(const hash_node&) = delete;
  hash_node& operator=(const hash_node&) = delete;

  std::uint64_t hash = 0; // set before insert(), and left alone while it is in the tree

private:
  template <class T>
  friend class hash_tree;
  hash_node* below_[2] = {};
};

// Of T, which derives from hash_node. It owns nothing.
template <class T>
class hash_tree {
public:
  hash_tree() noexcept = default;
  hash_tree(const hash_tree&) = delete;
  hash_tree& operator=(const hash_tree&) = delete;

  // The first with this hash for which `is(const T&)` holds, or null.
  template <class Is>
  [[nodiscard]] T* find(std::uint64_t hash, Is is) const noexcept {
    std::uint64_t bits = hash;
    for (hash_node* n = root_; n != nullptr; n = n->below_[bits & 1], bits >>= 1)
      if (n->hash == hash && is(static_cast<const T&>(*n)))
        return static_cast<T*>(n);
    return nullptr;
  }
  void insert(T& added) noexcept {
    hash_node& n = added;
    n.below_[0] = n.below_[1] = nullptr;
    *place_of(n.hash, nullptr) = &n;
  }
  // `gone` is in this tree.
  void erase(T& gone) noexcept {
    hash_node& n = gone;
    hash_node** const at = place_of(n.hash, &n);
    VTR_ASSERT(*at == &n);
    // Any leaf below it can take its place: their hashes begin with the same bits.
    hash_node** leaf = at;
    while ((*leaf)->below_[0] != nullptr || (*leaf)->below_[1] != nullptr)
      leaf = &(*leaf)->below_[(*leaf)->below_[0] == nullptr ? 1 : 0];
    hash_node* const instead = *leaf;
    *leaf = nullptr;
    if (instead == &n)
      return;
    instead->below_[0] = n.below_[0];
    instead->below_[1] = n.below_[1];
    *at = instead;
  }

private:
  // On the way of `hash`, the pointer to `wanted`, or the empty one at its end.
  hash_node** place_of(std::uint64_t hash, const hash_node* wanted) noexcept {
    hash_node** at = &root_;
    for (; *at != nullptr && *at != wanted; hash >>= 1)
      at = &(*at)->below_[hash & 1];
    return at;
  }
  hash_node* root_ = nullptr;
};

} // namespace vtr::mdns
