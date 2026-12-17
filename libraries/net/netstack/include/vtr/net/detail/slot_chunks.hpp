// The stack's connection slots, grown in chunks (decision 0113 item 15). The parts sized once at
// construction come from the stack's table run: a directory of one entry a chunk of the limit,
// bitmaps with summary levels (bit_tree.hpp) of the free slots, the chunks held and the wholly
// free chunks, and a generation a slot. The slots themselves come in chunks of up to
// chunk_max (fewer when the limit is smaller), each one page run from the stack's page source with
// every slot's extra bytes (an IPv6 stack's addresses) after its slots, taken when no held chunk
// has a free slot and given back when it is wholly free and another wholly free chunk is held (one
// spare; at trim(), a point where no slot is referenced, so a release inside a walk frees nothing
// under it). A slot never moves while its chunk is held (waiters and lent leases point into it). A
// refused chunk is a full table: acquire's nullopt, as when every slot of the limit is taken.
// Taking and releasing a slot, and finding the chunk to take, read a few words whatever the
// limit; trim reads a few words a chunk it gives back.
//
// Slot numbers are 32-bit, the limit under 2^31. A slot number reaches its slot through one
// load from the directory (`directory[i >> chunk_shift].slots[i & chunk_mask]`). The
// generations outlive the chunks, so a handle {index, generation} never matches a slot of
// a chunk given back and taken again. For the stack only (stack.hpp); its tests use it.
// The bodies of acquire, release and the chunks' growth are in slot_chunks_impl.hpp, which
// the stack's sources and the tests include (stack_internal.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/net/detail/bit_tree.hpp>

namespace vtr::net::detail {

inline constexpr unsigned chunk_shift = 5;
inline constexpr std::uint32_t chunk_max = std::uint32_t{1} << chunk_shift; // slots a chunk
inline constexpr std::uint32_t chunk_mask = chunk_max - 1;
inline constexpr std::uint32_t no_chunk = 0xffffffff;
// The largest limit: slot numbers stay non-negative as `std::int32_t` (the stack's 4-tuple
// index and timer heap positions keep -1 for none).
inline constexpr std::uint32_t max_slots = 0x7fffffff;

// Where chunks come from: the stack's page source behind two functions (protocol_stack's),
// so the stack's code names no allocator type. `take` returns null when refused; `give`
// takes what `take` returned, with the same size.
struct slot_chunk_source {
  void* ctx = nullptr;
  void* (*take)(void* ctx, std::size_t bytes) noexcept = nullptr;
  void (*give)(void* ctx, void* chunk, std::size_t bytes) noexcept = nullptr;
};

// A chunk's directory entry: its slots (null while it is not held) and how many are taken.
template <class Slot>
struct slot_chunk {
  Slot* slots = nullptr;
  std::uint32_t taken = 0;
};

// Slots `Slot` (default-constructible), numbered 0 to limit - 1, in chunks. A view of its
// sized-once parts: copied once, from the layout into the stack, which then owns the chunks.
template <class Slot>
class slot_chunks {
public:
  // The sized-once parts for `limit` slots: directory entries and bitmap words (the free
  // slots', the held chunks' and the wholly free chunks' trees).
  static constexpr std::size_t directory_size(std::size_t limit) noexcept {
    return (limit + chunk_max - 1) >> chunk_shift;
  }
  static constexpr std::size_t bitmap_words(std::size_t limit) noexcept {
    return bit_tree::words_for(limit) + 2 * bit_tree::words_for(directory_size(limit));
  }

  slot_chunks() noexcept = default;
  // `directory` (directory_size entries), `bits` (bitmap_words) and `generations` (one a
  // slot: its size is the limit) must outlive this, which holds no chunk yet; `extra_bytes`:
  // the bytes each slot has after the chunk's slots (extra()), 0 for none.
  slot_chunks(std::span<slot_chunk<Slot>> directory, std::span<std::uint64_t> bits,
              std::span<std::uint16_t> generations, std::size_t extra_bytes,
              slot_chunk_source source) noexcept;

  [[nodiscard]] std::uint32_t limit() const noexcept {
    return static_cast<std::uint32_t>(generations_.size());
  }
  // The bytes of one chunk (its slots and their extra bytes).
  [[nodiscard]] std::size_t chunk_bytes() const noexcept {
    return std::size_t{per_chunk_} * (sizeof(Slot) + extra_bytes_);
  }
  // Slot `i`, whose chunk is held (a taken slot's is).
  Slot& operator[](std::uint32_t i) noexcept {
    return directory_[i >> chunk_shift].slots[i & chunk_mask];
  }
  const Slot& operator[](std::uint32_t i) const noexcept {
    return directory_[i >> chunk_shift].slots[i & chunk_mask];
  }
  // Slot `i` if its chunk is held, else null (a stale handle's slot may be gone).
  [[nodiscard]] Slot* find(std::uint32_t i) noexcept {
    Slot* first = i < limit() ? directory_[i >> chunk_shift].slots : nullptr;
    return first == nullptr ? nullptr : first + (i & chunk_mask);
  }
  // Slot `i`'s extra bytes (extra_bytes of them), in its held chunk.
  [[nodiscard]] std::byte* extra(std::uint32_t i) noexcept {
    return reinterpret_cast<std::byte*>(directory_[i >> chunk_shift].slots + per_chunk_) +
           std::size_t{i & chunk_mask} * extra_bytes_;
  }
  // Its generation: acquire advances it, nothing else changes it.
  [[nodiscard]] std::uint16_t generation(std::uint32_t i) const noexcept { return generations_[i]; }

  // The lowest free slot of a held chunk, its generation advanced; with none, the lowest
  // chunk not held is taken and its first slot given. nullopt: every slot of the limit is
  // taken, or the page source refused the chunk. The caller sets the slot up.
  std::optional<std::uint32_t> acquire() noexcept;
  // Slot `i` (taken) is free again. A chunk it leaves wholly free becomes the spare, or,
  // with a spare held, makes trim_due(): nothing is given back here, so a caller walking
  // the slots or still holding this one may go on.
  void release(std::uint32_t i) noexcept;
  // Gives back every wholly free chunk but the lowest (the spare), when a release made
  // trim_due(). Only where no slot reference is held (the stack: before its timers run).
  void trim() noexcept;
  [[nodiscard]] bool trim_due() const noexcept { return trim_due_; }
  // Every held chunk's slots destroyed and the chunk given back (the stack's destruction).
  void give_back_all() noexcept;

  [[nodiscard]] std::size_t chunks_held() const noexcept { return held_; }
  [[nodiscard]] std::size_t taken() const noexcept { return taken_; } // slots taken

  // The slots of the held chunks, in slot order (taken or not; past the limit too, in the
  // last chunk: never taken): the walks of the rare paths and of the scans. A walk may
  // release slots (trim gives nothing back under it), not take them. Moving to the next
  // held chunk is out of line, so each walk inlines only a pointer step and a compare.
  template <bool Const>
  class basic_iterator {
  public:
    using entry = std::conditional_t<Const, const slot_chunk<Slot>, slot_chunk<Slot>>;
    using slot = std::conditional_t<Const, const Slot, Slot>;
    basic_iterator() noexcept = default; // the end
    basic_iterator(std::span<entry> directory, std::uint32_t per) noexcept
        : directory_(directory), per_(per) {
      next_chunk(0);
    }
    slot& operator*() const noexcept { return *at_; }
    basic_iterator& operator++() noexcept {
      if (++at_ == end_)
        next_chunk(chunk_ + 1);
      return *this;
    }
    bool operator==(const basic_iterator& o) const noexcept { return at_ == o.at_; }

  private:
    // The first held chunk from `from` on, or the end.
    [[gnu::noinline]] void next_chunk(std::uint32_t from) noexcept {
      for (chunk_ = from; chunk_ < directory_.size(); ++chunk_)
        if (directory_[chunk_].slots != nullptr) {
          at_ = directory_[chunk_].slots;
          end_ = at_ + per_;
          return;
        }
      at_ = end_ = nullptr;
    }
    std::span<entry> directory_{};
    slot* at_ = nullptr;
    slot* end_ = nullptr;
    std::uint32_t chunk_ = 0, per_ = 0;
  };
  basic_iterator<false> begin() noexcept { return {directory_, per_chunk_}; }
  basic_iterator<false> end() noexcept { return {}; }
  basic_iterator<true> begin() const noexcept { return {directory_, per_chunk_}; }
  basic_iterator<true> end() const noexcept { return {}; }

private:
  [[nodiscard]] std::uint32_t chunk_count() const noexcept {
    return static_cast<std::uint32_t>(directory_.size());
  }
  // Chunk `c`'s slots under the limit, as bits of its word of the free slots' tree (two
  // chunks a word at most).
  [[nodiscard]] std::uint64_t chunk_bits(std::uint32_t c) const noexcept;
  bool hold(std::uint32_t c) noexcept; // false: the page source refused it
  void give_back(std::uint32_t c) noexcept;

  std::span<slot_chunk<Slot>> directory_;
  // One bit a slot: set while it is taken, past the limit, or in a chunk not held, so the
  // lowest clear bit is the lowest free slot of a held chunk.
  bit_tree slots_;
  bit_tree held_chunks_; // one bit a chunk: set while held
  bit_tree free_chunks_; // one bit a chunk: clear while held and wholly free
  std::span<std::uint16_t> generations_;
  std::size_t extra_bytes_ = 0;
  slot_chunk_source source_{};
  std::uint32_t per_chunk_ = 0; // slots a chunk: chunk_max, or the limit when smaller
  std::size_t held_ = 0;
  std::size_t free_ = 0; // wholly free chunks held
  std::size_t taken_ = 0;
  bool trim_due_ = false; // a second wholly free chunk is held
};

} // namespace vtr::net::detail
