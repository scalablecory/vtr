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
// consistency, for bounded scenarios. What it does not: schedules with more preemptions,
// weaker orderings (a missing
// acquire or fence is invisible here; the stress tests under TSan and the AArch64 runs of
// phase 8 cover those), and unbounded loops (scenarios bound their retries).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <semaphore>
#include <thread>
#include <utility>
#include <vector>

namespace model {

class scheduler;
inline scheduler* current = nullptr;
inline thread_local int self = -1; // the model thread running here, -1 outside

class scheduler {
public:
  struct thread_state {
    std::binary_semaphore go{0};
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
  std::binary_semaphore back_{0};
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

} // namespace model
