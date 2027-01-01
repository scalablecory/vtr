// Cross-core message rings and the sleep/wake handshake (decision 0029). Only a multicore
// composition includes this header: the single-core profile links none of it.
//
//   spsc_ring<T, N>  one producer core, one consumer core
//   mpsc_ring<T, N>  any number of producer cores, one consumer core
//   wake_flag        the consumer says it is about to sleep; a producer that sees it rings
//                    the consumer's doorbell (no lost wakeup, no doorbell per message)
//   bell<Signal>     the flag with the doorbell, for a consumer that is a thread:
//                    `while (ring.wait(bell)) ring.drain(f);`
//
// Bounded: try_push fails when full and the caller decides (drop, retry later, or
// backpressure). drain(f, max) hands up to `max` values to `f` in FIFO order (per
// producer, for mpsc_ring); spsc_ring frees their cells in one publication, mpsc_ring
// frees each cell as it is taken (a sequence number per cell). A message is a value
// moved in and out (a lease included); never a reference into another core's state.
//
// Memory ordering (also the AArch64 argument):
//   spsc: the producer writes a cell, then publishes `tail` with release; the consumer
//     reads `tail` with acquire, so the cell's contents are visible, then publishes `head`
//     with release after it has moved the values out; the producer reads `head` with
//     acquire before reusing those cells. Each index has one writer.
//   mpsc (bounded array queue after D. Vyukov): each cell carries a sequence number.
//     Producers claim a position with a CAS on `tail` (relaxed: the claim orders nothing),
//     write the value, then store sequence = pos + 1 with release; the consumer loads the
//     sequence with acquire, moves the value out, and stores pos + N with release, which a
//     producer's acquire load of the sequence sees before reusing the cell. Lock-free, not
//     wait-free: a producer preempted between its claim and its publication delays the
//     consumer at that cell (later cells wait; FIFO is kept).
//   wake_flag: a Dekker pair. Consumer: store sleeping = 1, seq_cst fence, then look at
//     its queues again. Producer: publish the value, seq_cst fence, then load sleeping.
//     With both fences, at least one side sees the other's write: the consumer finds the
//     value (and does not sleep) or the producer finds the flag (and rings).
//
// Progress and reclamation: values live in the ring until drained; destroying a ring
// destroys what it holds (on the consumer's core, after every producer has stopped).
//
// The atomics are a policy (`A`): std::atomic in use; testing/model.hpp substitutes
// atomics that hand control to a scheduler between operations, to explore interleavings.
#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace vtr::sync {

struct std_atomics {
  template <class T>
  using atomic = std::atomic<T>;
  static void fence() noexcept { std::atomic_thread_fence(std::memory_order_seq_cst); }
};

inline constexpr std::size_t cache_line = 64;

template <class T, std::size_t N, class A = std_atomics>
class spsc_ring {
  static_assert(N >= 2 && std::has_single_bit(N), "a power of two, at least 2");
  static_assert(std::is_nothrow_move_constructible_v<T>);

public:
  spsc_ring() noexcept = default;
  spsc_ring(const spsc_ring&) = delete;
  ~spsc_ring() {
    drain([](T&&) noexcept {});
  }

  // Producer side. False (and `v` untouched) when full.
  bool try_push(T& v) noexcept {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t - head_cache_ == N) {
      head_cache_ = head_.load(std::memory_order_acquire);
      if (t - head_cache_ == N)
        return false;
    }
    ::new (cell(t)) T(std::move(v));
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }
  bool try_push(T&& v) noexcept { return try_push(v); }

  // Consumer side: up to `max` values, oldest first, to f(T&&); returns how many.
  template <class F>
  std::size_t drain(F&& f, std::size_t max = N) noexcept {
    std::size_t h = head_.load(std::memory_order_relaxed);
    const std::size_t t = tail_.load(std::memory_order_acquire);
    std::size_t n = 0;
    for (; h != t && n < max; ++h, ++n) {
      T* p = cell(h);
      f(std::move(*p));
      p->~T();
    }
    if (n)
      head_.store(h, std::memory_order_release);
    return n;
  }
  // Consumer side: nothing to drain (a value pushed concurrently may already be there).
  [[nodiscard]] bool empty() const noexcept {
    return head_.load(std::memory_order_relaxed) == tail_.load(std::memory_order_acquire);
  }
  // Consumer side: sleeps on a sync::bell until there is something to drain. False when the
  // bell is closed and nothing is left.
  template <class Bell>
  [[nodiscard]] bool wait(Bell& bell) noexcept {
    return bell.wait([this]() noexcept { return !empty(); });
  }
  static constexpr std::size_t capacity() noexcept { return N; }

private:
  T* cell(std::size_t i) noexcept {
    // T may be a pointer: its own size is the one meant.
    // NOLINTNEXTLINE(bugprone-sizeof-expression)
    return std::launder(reinterpret_cast<T*>(&cells_[(i & (N - 1)) * sizeof(T)]));
  }
  // Producer's line: its index and its stale view of the consumer's.
  alignas(cache_line) typename A::template atomic<std::size_t> tail_{0};
  std::size_t head_cache_ = 0;
  // Consumer's line.
  alignas(cache_line) typename A::template atomic<std::size_t> head_{0};
  // Sized for T itself, also when T is a pointer.
  // NOLINTNEXTLINE(bugprone-sizeof-expression)
  alignas(cache_line) alignas(T) std::byte cells_[N * sizeof(T)];
};

// An mpsc_ring's cells: packed (adjacent cells share a cache line, so producers writing
// neighbouring cells, and the consumer behind them, contend for the line) or padded to a
// line each, which costs 64 bytes a cell. Measured 2026-12-09 (sync README): two
// producers into one consumer, 81 ns a message packed, 68 to 70 ns padded; one thread,
// no difference. Padded suits a busy inbox with several producers; packed is the default.
enum class cell_layout { packed, padded };

template <class T, std::size_t N, class A = std_atomics, cell_layout L = cell_layout::packed>
class mpsc_ring {
  static_assert(N >= 2 && std::has_single_bit(N), "a power of two, at least 2");
  static_assert(std::is_nothrow_move_constructible_v<T>);

public:
  mpsc_ring() noexcept {
    for (std::size_t i = 0; i < N; ++i)
      cells_[i].seq.store(i, std::memory_order_relaxed);
  }
  mpsc_ring(const mpsc_ring&) = delete;
  ~mpsc_ring() {
    drain([](T&&) noexcept {});
  }

  // Any producer. False (and `v` untouched) when full.
  bool try_push(T& v) noexcept {
    std::size_t pos = 0;
    cell* c = claim(pos);
    if (!c)
      return false;
    ::new (c->value()) T(std::move(v));
    c->seq.store(pos + 1, std::memory_order_release);
    return true;
  }
  bool try_push(T&& v) noexcept { return try_push(v); }
  // Any producer: the value is default-initialized in its cell and `fill(T&)` writes it
  // there, with no temporary to move from (a large value is written once, and only as much
  // of it as `fill` writes). False, `fill` not called, when full.
  template <class F>
    requires std::is_nothrow_invocable_v<F&, T&>
  bool try_push_with(F&& fill) noexcept {
    static_assert(std::is_nothrow_default_constructible_v<T>);
    std::size_t pos = 0;
    cell* c = claim(pos);
    if (!c)
      return false;
    fill(*::new (c->value()) T);
    c->seq.store(pos + 1, std::memory_order_release);
    return true;
  }

  // The consumer: up to `max` values to f(T&&), stopping at the first cell not yet
  // published; returns how many.
  template <class F>
  std::size_t drain(F&& f, std::size_t max = N) noexcept {
    std::size_t n = 0;
    while (n < max) {
      cell& c = cells_[head_ & (N - 1)];
      if (c.seq.load(std::memory_order_acquire) != head_ + 1)
        break;
      T* p = c.value();
      f(std::move(*p));
      p->~T();
      c.seq.store(head_ + N, std::memory_order_release);
      ++head_;
      ++n;
    }
    return n;
  }
  [[nodiscard]] bool empty() const noexcept {
    return cells_[head_ & (N - 1)].seq.load(std::memory_order_acquire) != head_ + 1;
  }
  // Any producer: whether the next `values` pushes, at least one, find room, if they are all its
  // own. More than N never do: no cell is that many places ahead.
  [[nodiscard]] bool has_room(std::size_t values) const noexcept {
    const std::size_t last = tail_.load(std::memory_order_relaxed) + values - 1;
    const std::size_t seq = cells_[last & (N - 1)].seq.load(std::memory_order_acquire);
    return static_cast<std::ptrdiff_t>(seq - last) >= 0;
  }
  // The consumer: every cell is taken or claimed, so a push now would fail.
  [[nodiscard]] bool full() const noexcept {
    return tail_.load(std::memory_order_relaxed) - head_ >= N;
  }
  // Any producer: how many values were pushed before now, its own all among them; the count
  // wraps. And the consumer: how many it has taken.
  [[nodiscard]] std::size_t pushed() const noexcept {
    return tail_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::size_t taken() const noexcept { return head_; }
  // The consumer: sleeps on a sync::bell until there is something to drain. False when the
  // bell is closed and nothing is left.
  template <class Bell>
  [[nodiscard]] bool wait(Bell& bell) noexcept {
    return bell.wait([this]() noexcept { return !empty(); });
  }
  static constexpr std::size_t capacity() noexcept { return N; }

private:
  struct cell;
  // A producer's claim on the cell at the tail (its position in `pos`), or nullptr: full.
  cell* claim(std::size_t& pos) noexcept {
    pos = tail_.load(std::memory_order_relaxed);
    for (;;) {
      cell* c = &cells_[pos & (N - 1)];
      const std::size_t seq = c->seq.load(std::memory_order_acquire);
      const auto diff = static_cast<std::ptrdiff_t>(seq - pos);
      if (diff == 0) {
        if (tail_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
          return c; // claimed
        // pos now holds the current tail: try again there
      } else if (diff < 0) {
        return nullptr; // the cell still holds a value from a lap ago: full
      } else {
        pos = tail_.load(std::memory_order_relaxed); // another producer claimed it
      }
    }
  }
  using seq_type = typename A::template atomic<std::size_t>;
  // Packed: the members' own alignment, so the layout is what it was without the option.
  static constexpr std::size_t cell_align =
      L == cell_layout::padded ? std::max({cache_line, alignof(seq_type), alignof(T)})
                               : std::max(alignof(seq_type), alignof(T));
  struct alignas(cell_align) cell {
    seq_type seq{0};
    alignas(T) std::byte storage[sizeof(T)];
    T* value() noexcept { return std::launder(reinterpret_cast<T*>(storage)); }
  };
  alignas(cache_line) typename A::template atomic<std::size_t> tail_{0};
  alignas(cache_line) std::size_t head_ = 0; // the consumer's alone
  alignas(cache_line) cell cells_[N];
};

// The sleep/wake handshake between one consumer and its producers.
//
//   consumer:  if (nothing to drain) { flag.prepare_sleep(); if (still nothing) sleep();
//              flag.awake(); }
//   producer:  ring.try_push(v); if (flag.should_ring()) doorbell.ring();
//
// should_ring() returns true at most once per prepare_sleep() (the first producer to see
// the flag clears it), so a sleeping consumer gets one doorbell, not one per message.
template <class A = std_atomics>
class wake_flag {
public:
  void prepare_sleep() noexcept {
    sleeping_.store(1, std::memory_order_relaxed);
    A::fence();
  }
  void awake() noexcept { sleeping_.store(0, std::memory_order_relaxed); }
  // In place of awake() for a consumer that did not sleep after all: false when a producer
  // has seen the flag already, so that its doorbell has rung or is about to.
  [[nodiscard]] bool call_off() noexcept {
    return sleeping_.exchange(0, std::memory_order_relaxed) != 0;
  }
  [[nodiscard]] bool should_ring() noexcept {
    A::fence();
    return sleeping_.load(std::memory_order_relaxed) != 0 &&
           sleeping_.exchange(0, std::memory_order_relaxed) != 0;
  }

private:
  typename A::template atomic<std::uint32_t> sleeping_{0};
};

// What a bell sleeps on: std::binary_semaphore on a system with threads. Built from 0; as
// many acquire() return as release() were called, and never is more than one release open.
template <class S>
concept signal = std::is_constructible_v<S, int> && requires(S& s) {
  s.acquire();
  s.release();
};

// Wakes one consumer that sleeps while its ring is empty, and tells it when no more comes.
//
//   sync::bell<std::binary_semaphore> bell;
//   producer:  if (!ring.try_push(v)) ++left_out;
//              bell.ring();               // after each push, or after several
//              ...
//              bell.close();              // after the last ring of the last producer
//   consumer:  while (ring.wait(bell))
//                ring.drain(f);
//
// ring() is a fence and a load while the consumer is awake: only one that sleeps costs a
// release(). A bell that is closed stays so. It outlives the producers' last call, so its
// owner joins them before it goes.
template <signal Signal, class A = std_atomics>
class bell {
public:
  // Any producer, after what the consumer is to find.
  void ring() noexcept {
    if (flag_.should_ring())
      signal_.release();
  }
  // Once, when no producer will push any more.
  void close() noexcept {
    closed_.store(true, std::memory_order_release);
    ring();
  }
  // The consumer: sleeps until `ready()` is true, which looks whether there is something to
  // do. False when the bell is closed and there is nothing. A ring's wait() calls it; call it
  // for a consumer of several rings.
  template <class Ready>
    requires std::is_nothrow_invocable_r_v<bool, Ready&>
  [[nodiscard]] bool wait(Ready ready) noexcept {
    while (!ready()) {
      flag_.prepare_sleep();
      // Looked at before the ring: what was pushed before close() is then found.
      const bool closed = closed_.load(std::memory_order_acquire);
      const bool found = ready();
      if (found || closed) {
        if (!flag_.call_off())
          signal_.acquire(); // so that it does not end the next sleep
        return found;
      }
      signal_.acquire();
    }
    return true;
  }

private:
  wake_flag<A> flag_;
  typename A::template atomic<bool> closed_{false};
  Signal signal_{0};
};

} // namespace vtr::sync
