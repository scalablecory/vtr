// A small exhaustive interleaving checker for the cross-core algorithms (rings.hpp).
//
// The code under test runs unchanged with `model::atomics` as its atomics policy: every
// load, store, exchange, compare-exchange and fence hands control to a scheduler before
// and after it, so exactly one model thread runs between two such points, and the plain
// code after an atomic operation is a step of its own (another thread can run between a
// publication and the plain writes that follow it: publishing before writing the value
// is caught, not hidden inside one step). explore() runs a scenario
// again and again, once per schedule, depth first over the choice of which runnable thread
// takes the next step, until every schedule with at most `preemption_bound` preemptions
// has run (or `max_runs`).
//
// What it covers: every interleaving of the atomic operations with up to that many
// preemptions (switching away from a thread that could go on), under sequential
// consistency with `atomics`, and with `tso_atomics` under x86's total store order with
// every store delayed as long as TSO lets it be: a store waits in its thread's buffer
// until that thread's next fence, read-modify-write, seq_cst store or end, and the
// thread's own loads see it meanwhile (so a missing store-load fence, as in a Dekker
// handshake, is caught). What it does not: schedules with more preemptions, stores
// drained part way (TSO allows any drain point; the latest is the one that breaks a
// missing fence), the reorderings weaker models add (a missing acquire is invisible
// here; the stress tests under TSan and the AArch64 runs cover those), and unbounded
// loops (scenarios bound their retries).
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace model {

// A binary semaphore on a mutex and a condition variable. std::binary_semaphore (atomic
// wait, futex) hung this checker now and then under load: a handoff whose wakeup was lost
// stopped the run until ctest's timeout (2026-12-11: the mpsc case, which takes seconds,
// ran past 1800 s in linux-clang). This one cannot lose a release.
class handoff {
public:
  void release() {
    {
      std::lock_guard lock(m_);
      ready_ = true;
    }
    cv_.notify_one();
  }
  void acquire() {
    std::unique_lock lock(m_);
    cv_.wait(lock, [this] { return ready_; });
    ready_ = false;
  }

private:
  std::mutex m_;
  std::condition_variable cv_;
  bool ready_ = false;
};

class scheduler;
inline scheduler* current = nullptr;
inline thread_local int self = -1; // the model thread running here, -1 outside

// The running thread's store buffer (tso_atomics): each entry is a store not yet in
// memory, oldest first.
struct pending_store {
  void* where;
  std::uint64_t bits;
  void (*apply)(void* where, std::uint64_t bits);
};
inline thread_local std::vector<pending_store> store_buffer;
inline void drain_stores() {
  for (const auto& p : store_buffer)
    p.apply(p.where, p.bits);
  store_buffer.clear();
}

class scheduler {
public:
  struct thread_state {
    handoff go;
    bool finished = false;
  };

  // Called by a model thread before each atomic step: lets the scheduler pick who runs.
  void yield() {
    if (self < 0)
      return; // set-up and checks in the main thread are not scheduled
    const int me = self;
    back_.release();
    threads_[static_cast<std::size_t>(me)]->go.acquire();
  }

  // Runs `body` once per schedule. `body(sched)` adds threads with spawn() and returns a
  // check to run after they have all finished (it returns false on a violation).
  template <class Body>
  std::uint64_t explore(Body&& body, std::uint64_t max_runs, bool* violation) {
    std::vector<std::pair<std::size_t, std::size_t>> path; // (choice, options) per step
    std::uint64_t runs = 0;
    *violation = false;
    for (;;) {
      ++runs;
      threads_.clear();
      fns_.clear();
      auto check = body(*this);
      current = this;
      std::vector<std::thread> os;
      for (std::size_t i = 0; i < fns_.size(); ++i)
        os.emplace_back([this, i] {
          self = static_cast<int>(i);
          threads_[i]->go.acquire();
          fns_[i]();
          drain_stores(); // a thread's stores reach memory by its end
          threads_[i]->finished = true;
          back_.release();
        });
      std::size_t step = 0;
      std::size_t last = ~std::size_t{0}; // the thread that took the previous step
      unsigned preemptions = 0;
      for (;;) {
        // The options, in order: the running thread goes on (free); another thread takes
        // over, which preempts it (counted, at most `preemption_bound`) unless it has
        // finished or never started.
        std::vector<std::size_t> options;
        const bool running = last < threads_.size() && !threads_[last]->finished;
        if (running)
          options.push_back(last);
        if (!running || preemptions < preemption_bound)
          for (std::size_t i = 0; i < threads_.size(); ++i)
            if (!threads_[i]->finished && i != last)
              options.push_back(i);
        if (options.empty())
          break;
        if (step == path.size())
          path.emplace_back(0, options.size());
        const std::size_t pick = options[path[step].first];
        if (running && pick != last)
          ++preemptions;
        last = pick;
        ++step;
        threads_[pick]->go.release();
        back_.acquire();
      }
      for (auto& t : os)
        t.join();
      current = nullptr;
      if (!check()) {
        *violation = true;
        return runs;
      }
      // Next schedule: the deepest step with an untried choice.
      path.resize(step);
      while (!path.empty() && path.back().first + 1 == path.back().second)
        path.pop_back();
      if (path.empty() || runs >= max_runs)
        return runs;
      ++path.back().first;
    }
  }

  // Schedules with at most this many preemptions are explored (CHESS's preemption
  // bounding: the number of schedules grows polynomially in the steps instead of
  // exponentially; most concurrency bugs need very few preemptions).
  unsigned preemption_bound = 3;

  void spawn(std::function<void()> f) {
    threads_.push_back(std::make_unique<thread_state>());
    fns_.push_back(std::move(f));
  }

private:
  std::vector<std::unique_ptr<thread_state>> threads_;
  std::vector<std::function<void()>> fns_;
  handoff back_;
};

inline void step() {
  if (current)
    current->yield();
}

// A scheduling point before and after the operation (see the top).
struct around {
  around() { step(); }
  ~around() { step(); }
  around(const around&) = delete;
};

template <class T>
struct atomic {
  T v;
  constexpr atomic(T init = T{}) noexcept : v(init) {} // NOLINT: like std::atomic
  T load(std::memory_order = std::memory_order_seq_cst) const {
    around a;
    return v;
  }
  void store(T x, std::memory_order = std::memory_order_seq_cst) {
    around a;
    v = x;
  }
  T exchange(T x, std::memory_order = std::memory_order_seq_cst) {
    around a;
    return std::exchange(v, x);
  }
  bool compare_exchange_weak(T& expected, T desired,
                             std::memory_order = std::memory_order_seq_cst) {
    around a;
    if (v == expected) {
      v = desired;
      return true;
    }
    expected = v;
    return false;
  }
};

struct atomics {
  template <class T>
  using atomic = model::atomic<T>;
  static void fence() { around a; }
};

// Total store order (see the top): stores other than seq_cst wait in the thread's buffer;
// loads see the thread's own newest buffered store of the variable, else memory;
// exchange, compare-exchange, a seq_cst store and a fence drain the buffer first (x86's
// locked instructions and MFENCE).
template <class T>
struct tso_atomic {
  static_assert(sizeof(T) <= sizeof(std::uint64_t) && std::is_trivially_copyable_v<T>);
  T v;
  constexpr tso_atomic(T init = T{}) noexcept : v(init) {} // NOLINT: like std::atomic
  T load(std::memory_order = std::memory_order_seq_cst) const {
    around a;
    for (auto it = store_buffer.rbegin(); it != store_buffer.rend(); ++it)
      if (it->where == &v) {
        T x;
        std::memcpy(&x, &it->bits, sizeof(T));
        return x;
      }
    return v;
  }
  void store(T x, std::memory_order mo = std::memory_order_seq_cst) {
    around a;
    if (mo == std::memory_order_seq_cst) {
      drain_stores();
      v = x;
      return;
    }
    std::uint64_t bits = 0;
    std::memcpy(&bits, &x, sizeof(T));
    store_buffer.push_back(
        {&v, bits, [](void* w, std::uint64_t b) { std::memcpy(w, &b, sizeof(T)); }});
  }
  T exchange(T x, std::memory_order = std::memory_order_seq_cst) {
    around a;
    drain_stores();
    return std::exchange(v, x);
  }
  bool compare_exchange_weak(T& expected, T desired,
                             std::memory_order = std::memory_order_seq_cst) {
    around a;
    drain_stores();
    if (v == expected) {
      v = desired;
      return true;
    }
    expected = v;
    return false;
  }
};

struct tso_atomics {
  template <class T>
  using atomic = model::tso_atomic<T>;
  static void fence() {
    around a;
    drain_stores();
  }
};

} // namespace model
