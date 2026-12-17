// The bodies of slot_chunks.hpp's taking and giving: the lowest free slot from the free
// slots' tree, the lowest chunk not held taken from the page source when no held one has a
// free slot, and the wholly free chunks but one given back by trim (decision 0113 item 15).
// Each reads a few words of the trees (bit_tree.hpp) whatever the limit. Included by the
// stack's sources (stack_internal.hpp) and its tests.
#pragma once

#include <bit>
#include <new>
#include <vtr/net/detail/slot_chunks.hpp>

namespace vtr::net::detail {

template <class Slot>
slot_chunks<Slot>::slot_chunks(std::span<slot_chunk<Slot>> directory, std::span<std::uint64_t> bits,
                               std::span<std::uint16_t> generations, std::size_t extra_bytes,
                               slot_chunk_source source) noexcept
    : directory_(directory), generations_(generations), extra_bytes_(extra_bytes), source_(source),
      per_chunk_(limit() < chunk_max ? limit() : chunk_max) {
  const std::size_t slot_words = bit_tree::words_for(limit());
  const std::size_t chunk_words = bit_tree::words_for(directory.size());
  // No chunk held: no slot free, every chunk free to take, none wholly free.
  slots_ = bit_tree(bits.first(slot_words), limit());
  held_chunks_ = bit_tree(bits.subspan(slot_words, chunk_words), directory.size(), true);
  free_chunks_ = bit_tree(bits.subspan(slot_words + chunk_words, chunk_words), directory.size());
}

template <class Slot>
std::uint64_t slot_chunks<Slot>::chunk_bits(std::uint32_t c) const noexcept {
  const std::uint32_t first = c << chunk_shift;
  const std::uint32_t under_limit = limit() - first < per_chunk_ ? limit() - first : per_chunk_;
  return ((std::uint64_t{1} << under_limit) - 1) << ((c & 1) * chunk_max);
}

template <class Slot>
std::optional<std::uint32_t> slot_chunks<Slot>::acquire() noexcept {
  std::size_t i = slots_.lowest_clear();
  if (i == bit_tree::none) {
    // Every held chunk is full: the lowest chunk not held, if the page source gives it.
    const std::size_t c = held_chunks_.lowest_clear();
    if (c == bit_tree::none || !hold(static_cast<std::uint32_t>(c)))
      return std::nullopt;
    i = c << chunk_shift;
  }
  const auto slot = static_cast<std::uint32_t>(i);
  slots_.set(slot);
  const std::uint32_t c = slot >> chunk_shift;
  if (directory_[c].taken++ == 0) { // no longer wholly free
    free_chunks_.set(c);
    --free_;
  }
  ++taken_;
  ++generations_[slot];
  return slot;
}

template <class Slot>
void slot_chunks<Slot>::release(std::uint32_t i) noexcept {
  slots_.clear(i);
  --taken_;
  const std::uint32_t c = i >> chunk_shift;
  if (--directory_[c].taken != 0)
    return;
  free_chunks_.clear(c);
  if (++free_ > 1)
    trim_due_ = true; // the first wholly free chunk is the spare, kept for the next burst
}

template <class Slot>
void slot_chunks<Slot>::trim() noexcept {
  if (!trim_due_)
    return;
  trim_due_ = false;
  // The lowest wholly free chunk stays as the spare; the others go back, so the slots in
  // use gather low.
  const std::size_t spare = free_chunks_.lowest_clear();
  if (spare == bit_tree::none)
    return; // a release made it due, a take since emptied the list again
  for (std::size_t c = free_chunks_.next_clear(spare + 1); c != bit_tree::none;
       c = free_chunks_.next_clear(c + 1))
    give_back(static_cast<std::uint32_t>(c));
}

template <class Slot>
bool slot_chunks<Slot>::hold(std::uint32_t c) noexcept {
  void* run = source_.take(source_.ctx, chunk_bytes());
  if (run == nullptr)
    return false;
  auto* slots = static_cast<Slot*>(run);
  for (std::uint32_t k = 0; k < per_chunk_; ++k)
    ::new (static_cast<void*>(slots + k)) Slot();
  directory_[c] = {slots, 0};
  slots_.clear_bits(c / 2, chunk_bits(c));
  held_chunks_.set(c);
  free_chunks_.clear(c); // wholly free until acquire takes its first slot
  ++free_;
  ++held_;
  return true;
}

template <class Slot>
void slot_chunks<Slot>::give_back(std::uint32_t c) noexcept {
  Slot* slots = directory_[c].slots;
  for (std::uint32_t k = 0; k < per_chunk_; ++k)
    slots[k].~Slot();
  source_.give(source_.ctx, slots, chunk_bytes());
  if (directory_[c].taken == 0)
    --free_;
  taken_ -= directory_[c].taken;
  directory_[c] = {};
  slots_.set_bits(c / 2, chunk_bits(c));
  held_chunks_.clear(c);
  free_chunks_.set(c);
  --held_;
}

template <class Slot>
void slot_chunks<Slot>::give_back_all() noexcept {
  for (std::uint32_t c = 0; c < directory_.size(); ++c)
    if (directory_[c].slots != nullptr)
      give_back(c);
  trim_due_ = false;
}

} // namespace vtr::net::detail
