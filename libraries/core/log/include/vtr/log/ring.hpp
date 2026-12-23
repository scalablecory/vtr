// The per-core record ring (decision 0108 item 21): `N` records, one producer (task
// context on the ring's core; interrupt handlers do not log) and one consumer (the drain).
// A record is built in its slot (`reserve`, fill, `commit`), never copied in. A full ring
// refuses the record: the producer counts the drop in the ring's drop total, and each
// record it commits carries that total (`record::drops`), so the drain reports a gap
// where it happened: before the record, the drops its total has past what the drain has
// reported (`unreported_before`). Drops with no record after them (the end of a burst)
// the drain finds with every ring empty (`unreported`) and reports then.
//
// `Shared` selects the multicore form: the indices are atomics, published with release
// and read with acquire (the producer's writes to a slot happen before the consumer reads
// it; the consumer's reads happen before the producer reuses it), and the drop total is a
// relaxed atomic the consumer reads. Read with the ring empty, it may count drops made
// after a record published meanwhile: those are reported before that record, and that
// record then reports none. The single-core form has no atomics.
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
  // Publishes the slot reserve() gave, stamping the ring's drop total (its low 32 bits).
  void commit() noexcept {
    const std::size_t tail = load_own(tail_);
    slots_[tail & (N - 1)].drops = static_cast<std::uint32_t>(dropped());
    publish(tail_, tail + 1);
  }
  // Counts `count` records refused: reserve() found the ring full, or the producer refused
  // a group of records room() could not take whole.
  void drop(std::size_t count = 1) noexcept {
    if constexpr (Shared)
      dropped_.fetch_add(count, std::memory_order_relaxed);
    else
      dropped_ += count;
  }
  // How many records reserve() would take now, one after another. Only the consumer
  // changes it meanwhile, and only upwards.
  [[nodiscard]] std::size_t room() const noexcept {
    return N - (load_own(tail_) - load_other(head_));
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
  // Drops before `next` (this ring's front) that the consumer has not reported: its stamped
  // total past the reported count (0 when an earlier unreported() read already counted
  // them; the difference is taken modulo 2^32, so 2^31 drops between two reports is the
  // most it counts).
  [[nodiscard]] std::uint32_t unreported_before(const record& next) const noexcept {
    const auto gap = static_cast<std::int32_t>(next.drops - static_cast<std::uint32_t>(reported_));
    return gap > 0 ? static_cast<std::uint32_t>(gap) : 0;
  }
  // Drops the consumer has not reported, read with the ring empty (the header comment).
  [[nodiscard]] std::uint64_t unreported() const noexcept {
    const std::uint64_t total = dropped();
    return total > reported_ ? total - reported_ : 0;
  }
  // The consumer reported `count` more drops.
  void reported(std::uint64_t count) noexcept { reported_ += count; }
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
  cell<std::uint64_t> dropped_{0}; // the producer's: every drop; the consumer reads it
  std::uint64_t reported_ = 0;     // the consumer's: drops it has reported
};

} // namespace vtr::log
