// What the general heap writes in a free block, and what it checks (decision 0205 items 4 and
// 17). A policy is a type with only static members, chosen at compile time:
//   no_hardening  a free block holds the next free block's address. Nothing is checked, and
//                 the page and the heap keep nothing for it.
//   hardened      the default. A free block holds the next one's address encoded with its
//                 page's key, and a mark computed from that word, the block's own address and
//                 the key. A block whose mark no longer fits when it is handed out was written
//                 to after its free, or by an overflow from the block before it: that panics.
//                 A block whose mark fits when it is freed is free already: the heap panics.
// A mark is in the free block itself, so no block is larger for it. What it does not see: a
// write past a block into one that is out, and a write that is undone before the next look.
//
// The two words of a free block give its page's key to whoever knows the block's address.
// They are cleared when the block is handed out, so what still shows a key is a read of a
// block after its free, and a block made of memory that held other blocks, whose words stay
// inside it until its caller writes there.
#pragma once

#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <vtr/core/panic.hpp>

namespace vtr::gheap {

// The first word of a free block: the next free block of its list, as the policy encodes it.
struct free_link {
  std::uintptr_t bits;
};

// Hardening policy: links are the pointers themselves.
struct no_hardening {
  static constexpr bool checks = false;
  static constexpr std::size_t link_bytes = sizeof(free_link);
  struct page_key {};
  struct seed {};
  // Draws pages' keys: none to draw.
  struct key_source {
    constexpr key_source(seed, std::uintptr_t) noexcept {}
    static constexpr page_key next() noexcept { return {}; }
  };
  static std::uintptr_t encode(page_key, free_link* next) noexcept {
    return reinterpret_cast<std::uintptr_t>(next);
  }
  static free_link* decode(page_key, std::uintptr_t bits) noexcept {
    return reinterpret_cast<free_link*>(bits);
  }
  static void link(page_key key, free_link* block, free_link* next) noexcept {
    block->bits = encode(key, next);
  }
  static constexpr bool marked(page_key, const void*) noexcept { return true; }
  static void unmark(free_link*) noexcept {}
};

// Hardening policy, the default: encoded links, and a mark in every free block.
struct hardened {
  static constexpr bool checks = true;
  static constexpr std::size_t link_bytes = 2 * sizeof(free_link);

  // The key, from the host's entropy. No default: a page without one does not compile.
  struct page_key {
    explicit constexpr page_key(std::uintptr_t entropy) noexcept : bits(entropy) {}
    std::uintptr_t bits;
  };
  // What every key of a program is drawn from: 64 bits of the host's entropy. No default.
  struct seed {
    explicit constexpr seed(std::uint64_t entropy) noexcept : bits(entropy) {}
    std::uint64_t bits;
  };
  // Draws one heap's page keys (SplitMix64); `heap` tells the heaps of one seed apart. Not a
  // cipher: whoever learns one page's whole key can compute the heap's later ones.
  class key_source {
  public:
    constexpr key_source(seed from, std::uintptr_t heap) noexcept
        : state_(from.bits ^ (heap * 0xd6e8feb86659fd93u)) {}
    constexpr page_key next() noexcept {
      state_ += 0x9e3779b97f4a7c15u;
      std::uint64_t mixed = state_;
      mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9u;
      mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebu;
      return page_key(static_cast<std::uintptr_t>(mixed ^ (mixed >> 31)));
    }

  private:
    std::uint64_t state_; // advances with each key
  };

  static std::uintptr_t encode(page_key key, free_link* next) noexcept {
    return reinterpret_cast<std::uintptr_t>(next) ^ key.bits;
  }
  static free_link* decode(page_key key, std::uintptr_t bits) noexcept {
    return reinterpret_cast<free_link*>(bits ^ key.bits);
  }
  // Writes both words of a free block.
  static void link(page_key key, free_link* block, free_link* next) noexcept {
    block->bits = encode(key, next);
    write_second(block, mark_of(key, block, block->bits));
  }
  // Whether `block` holds a free block's two words, unchanged. For a block that is out this
  // is false but for one chance in 2^64 (2^32 on a 32-bit target, where the heap looks
  // further before it calls it a double free).
  static bool marked(page_key key, const void* block) noexcept {
    std::uintptr_t words[2];
    __builtin_memcpy(words, block, sizeof words);
    return words[1] == mark_of(key, block, words[0]);
  }
  // Clears both words of a block about to be handed out: it no longer looks free, and does
  // not show the key to its caller (the link to no block is the key itself).
  static void unmark(free_link* block) noexcept {
    block->bits = 0;
    write_second(block, 0);
  }

private:
  static std::uintptr_t mark_of(page_key key, const void* block, std::uintptr_t bits) noexcept {
    return bits ^ reinterpret_cast<std::uintptr_t>(block) ^
           std::rotl(key.bits, sizeof(std::uintptr_t) * CHAR_BIT / 2);
  }
  static void write_second(free_link* block, std::uintptr_t word) noexcept {
    __builtin_memcpy(reinterpret_cast<std::byte*>(block) + sizeof(free_link), &word, sizeof word);
  }
};

} // namespace vtr::gheap
