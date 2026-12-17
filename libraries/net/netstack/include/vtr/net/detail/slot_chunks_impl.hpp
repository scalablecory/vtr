// The bodies of slot_chunks.hpp's taking and giving: the lowest free slot from the bitmap,
// a chunk taken from the page source when no held one has a free slot, and the wholly free
// chunks but one given back by trim (decision 0113 item 15). Included by the stack's
// sources (stack_internal.hpp) and its tests.
#pragma once

#include <bit>
#include <new>
#include <vtr/net/detail/slot_chunks.hpp>

namespace vtr::net::detail {

template <class Slot>
slot_chunks<Slot>::slot_chunks(std::span<slot_chunk<Slot>> directory, std::span<std::uint64_t> bits,
                               std::span<std::uint16_t> generations, std::size_t extra_bytes,
                               slot_chunk_source source) noexcept
    : directory_(directory), bits_(bits), generations_(generations), extra_bytes_(extra_bytes),
      source_(source), per_chunk_(limit() < chunk_max ? limit() : chunk_max) {
  for (auto& word : bits_)
    word = ~std::uint64_t{0}; // no chunk held: no slot free
}

template <class Slot>
std::uint64_t slot_chunks<Slot>::chunk_bits(std::uint32_t c) const noexcept {
  const std::uint32_t first = c << chunk_shift;
  const std::uint32_t under_limit = limit() - first < per_chunk_ ? limit() - first : per_chunk_;
  return ((std::uint64_t{1} << under_limit) - 1) << ((c & 1) * chunk_max);
}

template <class Slot>
std::optional<std::uint32_t> slot_chunks<Slot>::acquire() noexcept {
  while (free_word_ < bits_.size() && bits_[free_word_] == ~std::uint64_t{0})
    ++free_word_;
  std::uint32_t i = 0;
  if (free_word_ < bits_.size()) {
    i = static_cast<std::uint32_t>(free_word_ * 64 +
                                   static_cast<unsigned>(std::countr_one(bits_[free_word_])));
  } else {
    // Every held chunk is full: the lowest chunk not held, if the page source gives it.
    while (free_chunk_ < chunk_count() && directory_[free_chunk_].slots != nullptr)
      ++free_chunk_;
    if (free_chunk_ == chunk_count() || !hold(free_chunk_))
      return std::nullopt;
    i = free_chunk_ << chunk_shift;
  }
  bits_[i / 64] |= std::uint64_t{1} << (i % 64);
  const std::uint32_t c = i >> chunk_shift;
  ++directory_[c].taken;
  if (spare_ == c)
    spare_ = no_chunk;
  ++generations_[i];
  return i;
}

template <class Slot>
void slot_chunks<Slot>::release(std::uint32_t i) noexcept {
  bits_[i / 64] &= ~(std::uint64_t{1} << (i % 64));
  if (i / 64 < free_word_)
    free_word_ = i / 64;
  const std::uint32_t c = i >> chunk_shift;
  if (--directory_[c].taken != 0)
    return;
  if (spare_ == no_chunk)
    spare_ = c; // the one spare: kept for the next burst
  else
    trim_due_ = true;
}

template <class Slot>
void slot_chunks<Slot>::trim() noexcept {
  if (!trim_due_)
    return;
  trim_due_ = false;
  // The lowest wholly free chunk stays as the spare; the others go back, so the slots in
  // use gather low.
  spare_ = no_chunk;
  for (std::uint32_t c = 0; c < chunk_count(); ++c) {
    if (directory_[c].slots == nullptr || directory_[c].taken != 0)
      continue;
    if (spare_ == no_chunk)
      spare_ = c;
    else
      give_back(c);
  }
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
  bits_[c / 2] &= ~chunk_bits(c);
  if (c / 2 < free_word_)
    free_word_ = c / 2;
  ++held_;
  return true;
}

template <class Slot>
void slot_chunks<Slot>::give_back(std::uint32_t c) noexcept {
  Slot* slots = directory_[c].slots;
  for (std::uint32_t k = 0; k < per_chunk_; ++k)
    slots[k].~Slot();
  source_.give(source_.ctx, slots, chunk_bytes());
  directory_[c] = {};
  bits_[c / 2] |= chunk_bits(c);
  if (c < free_chunk_)
    free_chunk_ = c;
  --held_;
}

template <class Slot>
void slot_chunks<Slot>::give_back_all() noexcept {
  for (std::uint32_t c = 0; c < chunk_count(); ++c)
    if (directory_[c].slots != nullptr)
      give_back(c);
  spare_ = no_chunk;
  trim_due_ = false;
}

} // namespace vtr::net::detail
