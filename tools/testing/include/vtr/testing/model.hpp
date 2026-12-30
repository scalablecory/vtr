// A small exhaustive interleaving checker for cross-core algorithms, for tests (hosted).
//
// The code under test runs unchanged with `atomics` as its atomics policy: every load,
// store, exchange, compare-exchange, addition and fence hands control to a scheduler before
// and after it, so exactly one model thread runs between two such points, and the plain
// code after an atomic operation is a step of its own (another thread can run between a
// publication and the plain writes that follow it: publishing before writing the value
// is caught, not hidden inside one step). scheduler::explore() runs a scenario again and
// again, once per schedule, depth first over the choice of which runnable thread takes the
// next step, until every schedule with at most `preemption_bound` preemptions has run (or
// `max_runs`).
//
// What it covers: every interleaving of the atomic operations with up to that many
// preemptions (switching away from a thread that could go on), under sequential
// consistency with `atomics`, and with `tso_atomics` under x86's total store order with
// every store delayed as long as TSO lets it be: a store waits in its thread's buffer
// until that thread's next fence, read-modify-write, seq_cst store, pause or end, and the
// thread's own loads see it meanwhile (so a missing store-load fence, as in a Dekker
// handshake, is caught). What it does not: schedules with more preemptions, stores
// drained part way (TSO allows any drain point; the latest is the one that breaks a
// missing fence), and the reorderings weaker models add (a missing acquire is invisible
// here; threaded tests under TSan cover those).
//
// A loop that waits for another thread, such as a spin lock's, calls spin_pause() in its
// body; any other loop has to be bounded by the scenario, or the search never ends.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vtr/testing/model_scheduler.hpp>

namespace vtr::testing::model {

inline void step() {
  if (current)
    current->yield();
}
// For the body of a loop that waits (scheduler::pause).
inline void spin_pause() {
  if (current)
    current->pause();
}

// A scheduling point before and after the operation (see the top).
struct around {
  around() { step(); }
  ~around() { step(); }
  around(const around&) = delete;
};

// std::atomic's operations as steps of the model, under sequential consistency.
template <class T>
struct atomic {
  T value;
  constexpr atomic(T init = T{}) noexcept : value(init) {} // NOLINT: like std::atomic
  T load(std::memory_order = std::memory_order_seq_cst) const {
    const around a;
    return value;
  }
  void store(T next, std::memory_order = std::memory_order_seq_cst) {
    const around a;
    set(next);
  }
  T exchange(T next, std::memory_order = std::memory_order_seq_cst) {
    const around a;
    const T old = value;
    set(next);
    return old;
  }
  bool compare_exchange_weak(T& expected, T desired,
                             std::memory_order = std::memory_order_seq_cst) {
    const around a;
    if (value == expected) {
      set(desired);
      return true;
    }
    expected = value;
    return false;
  }
  bool compare_exchange_weak(T& expected, T desired, std::memory_order success, std::memory_order) {
    return compare_exchange_weak(expected, desired, success);
  }
  T fetch_add(T amount, std::memory_order = std::memory_order_seq_cst)
    requires std::is_integral_v<T>
  {
    const around a;
    const T old = value;
    set(static_cast<T>(old + amount));
    return old;
  }
  T fetch_sub(T amount, std::memory_order = std::memory_order_seq_cst)
    requires std::is_integral_v<T>
  {
    const around a;
    const T old = value;
    set(static_cast<T>(old - amount));
    return old;
  }

private:
  void set(T next) {
    if (!(value == next))
      ++memory_changes;
    value = next;
  }
};

// The atomics policy of the rings: sequential consistency.
struct atomics {
  template <class T>
  using atomic = model::atomic<T>;
  static void fence() { const around a; }
};

// Total store order (see the top): stores other than seq_cst wait in the thread's buffer;
// loads see the thread's own newest buffered store of the variable, else memory;
// exchange, compare-exchange, fetch_add, a seq_cst store and a fence drain the buffer first
// (x86's locked instructions and MFENCE).
template <class T>
struct tso_atomic {
  static_assert(sizeof(T) <= sizeof(std::uint64_t) && std::is_trivially_copyable_v<T>);
  T value;
  constexpr tso_atomic(T init = T{}) noexcept : value(init) {} // NOLINT: like std::atomic
  T load(std::memory_order = std::memory_order_seq_cst) const {
    const around a;
    for (auto it = store_buffer->rbegin(); it != store_buffer->rend(); ++it)
      if (it->where == &value) {
        T buffered;
        std::memcpy(&buffered, &it->bits, sizeof(T));
        return buffered;
      }
    return value;
  }
  void store(T next, std::memory_order order = std::memory_order_seq_cst) {
    const around a;
    if (order == std::memory_order_seq_cst) {
      drain_stores();
      set(next);
      return;
    }
    std::uint64_t bits = 0;
    std::memcpy(&bits, &next, sizeof(T));
    store_buffer->push_back({&value, bits, [](void* where, std::uint64_t from) {
                               std::memcpy(where, &from, sizeof(T));
                             }});
  }
  T exchange(T next, std::memory_order = std::memory_order_seq_cst) {
    const around a;
    drain_stores();
    const T old = value;
    set(next);
    return old;
  }
  T fetch_add(T amount, std::memory_order = std::memory_order_seq_cst)
    requires std::is_integral_v<T>
  {
    const around a;
    drain_stores();
    const T old = value;
    set(static_cast<T>(old + amount));
    return old;
  }
  bool compare_exchange_weak(T& expected, T desired,
                             std::memory_order = std::memory_order_seq_cst) {
    const around a;
    drain_stores();
    if (value == expected) {
      set(desired);
      return true;
    }
    expected = value;
    return false;
  }

private:
  void set(T next) {
    if (!(value == next))
      ++memory_changes;
    value = next;
  }
};

// The atomics policy of the rings: total store order.
struct tso_atomics {
  template <class T>
  using atomic = model::tso_atomic<T>;
  static void fence() {
    const around a;
    drain_stores();
  }
};

} // namespace vtr::testing::model
