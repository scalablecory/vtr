// The per-core record ring (decision 0108 item 21): `N` records, one producer (task
// context on the ring's core; interrupt handlers do not log) and one consumer (the drain).
// A record is built in its slot (`reserve`, fill, `commit`), never copied in. A full ring
// refuses the record: the producer counts the drop, and the next record it commits
// carries the count in `dropped_before`, so the drain reports the gap where it happened.
//
// `Shared` selects the multicore form: the indices are atomics, published with release
// and read with acquire (the producer's writes to a slot happen before the consumer reads
// it; the consumer's reads happen before the producer reuses it), and the drop total is a
// relaxed atomic the consumer's stats read. The single-core form has no atomics.
#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/log/record.hpp>

namespace vtr::log {

// One core's ring of N records (the header comment).
template <std::size_t N, bool Shared>
class ring {
  static_assert(N >= 2 && std::has_single_bit(N), "ring_records is a power of two, at least 2");

  template <class T>
  using cell = std::conditional_t<Shared, std::atomic<T>, T>;

public:
  ring() noexcept = default;
  ring(const ring&) = delete;
  ring& operator=(const ring&) = delete;

  // --- producer ------------------------------------------------------------------------
  // The slot for the next record, or null when the ring is full. The slot's contents are
  // stale: the producer sets every member a sink reads before commit().
  [[nodiscard]] record* reserve() noexcept {
    const std::size_t tail = load_own(tail_);
    if (tail - load_other(head_) == N)
      return nullptr;
    return &slots_[tail & (N - 1)];
  }
  // Publishes the slot reserve() gave, stamping the drops since the previous commit.
  void commit() noexcept {
    const std::size_t tail = load_own(tail_);
    slots_[tail & (N - 1)].dropped_before = pending_drops_;
    pending_drops_ = 0;
    publish(tail_, tail + 1);
  }
  // Counts a record refused because reserve() found the ring full. Saturates.
  void drop() noexcept {
    if (pending_drops_ != UINT32_MAX)
      ++pending_drops_;
    if constexpr (Shared)
      dropped_.fetch_add(1, std::memory_order_relaxed);
    else
      ++dropped_;
  }

  // --- consumer ------------------------------------------------------------------------
  // The oldest record, or null when the ring is empty. It stays valid, and the consumer may
  // change it, until pop().
  [[nodiscard]] record* front() noexcept {
    const std::size_t head = load_own(head_);
    if (load_other(tail_) == head)
      return nullptr;
    return &slots_[head & (N - 1)];
  }
  // Frees the record front() gave.
  void pop() noexcept { publish(head_, load_own(head_) + 1); }

  // Records refused since construction (read on any core; approximate while producing).
  [[nodiscard]] std::uint64_t dropped() const noexcept {
    if constexpr (Shared)
      return dropped_.load(std::memory_order_relaxed);
    else
      return dropped_;
  }
  // Drops not yet stamped on a committed record (the producer's side).
  [[nodiscard]] std::uint32_t pending_drops() const noexcept { return pending_drops_; }
  static constexpr std::size_t capacity() noexcept { return N; }

private:
  static std::size_t load_own(const cell<std::size_t>& c) noexcept {
    if constexpr (Shared)
      return c.load(std::memory_order_relaxed);
    else
      return c;
  }
  static std::size_t load_other(const cell<std::size_t>& c) noexcept {
    if constexpr (Shared)
      return c.load(std::memory_order_acquire);
    else
      return c;
  }
  static void publish(cell<std::size_t>& c, std::size_t v) noexcept {
    if constexpr (Shared)
      c.store(v, std::memory_order_release);
    else
      c = v;
  }

  record slots_[N];
  // Each index has one writer: tail_ the producer, head_ the consumer. Both only grow;
  // their difference is the number of records held (wrapping is harmless: N divides 2^64).
  alignas(Shared ? 64 : alignof(std::size_t)) cell<std::size_t> tail_{0};
  alignas(Shared ? 64 : alignof(std::size_t)) cell<std::size_t> head_{0};
  std::uint32_t pending_drops_ = 0; // the producer's: drops since its last commit
  cell<std::uint64_t> dropped_{0};  // the producer's: every drop; the consumer reads it
};

} // namespace vtr::log
