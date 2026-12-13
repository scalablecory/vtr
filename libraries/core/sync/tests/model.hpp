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
//
// The model threads are fibers (ucontext) on the test's one OS thread: a step is a
// context switch, not a handoff between OS threads. With OS threads (until 2026-12-12)
// every step waited for the scheduler to wake a thread, so the run time followed the
// machine's load: the test took 126 s at load 20 on linux-gcc, 7 s with fibers.
// The switches are annotated for ASan and TSan, which otherwise lose track of the stack.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <type_traits>
#include <ucontext.h>
#include <utility>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
#define VTR_MODEL_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VTR_MODEL_ASAN 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define VTR_MODEL_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define VTR_MODEL_TSAN 1
#endif
#endif
#if defined(VTR_MODEL_ASAN)
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#endif
#if defined(VTR_MODEL_TSAN)
#include <sanitizer/tsan_interface.h>
#endif

namespace model {

class scheduler;
inline scheduler* current = nullptr;
inline int self = -1; // the model thread running now, -1 for the test itself

// A model thread's store buffer (tso_atomics): each entry is a store not yet in memory,
// oldest first. `store_buffer` is the running thread's (the test's own, always empty,
// outside the model threads).
struct pending_store {
  void* where;
  std::uint64_t bits;
  void (*apply)(void* where, std::uint64_t bits);
};
inline std::vector<pending_store> outside_buffer;
inline std::vector<pending_store>* store_buffer = &outside_buffer;
inline void drain_stores() {
  for (const auto& p : *store_buffer)
    p.apply(p.where, p.bits);
  store_buffer->clear();
}

class scheduler {
public:
  struct thread_state {
    ucontext_t ctx{};
    std::unique_ptr<std::byte[]> stack;
    std::vector<pending_store> stores;
    bool finished = false;
#if defined(VTR_MODEL_ASAN)
    void* fake_stack = nullptr;
#endif
#if defined(VTR_MODEL_TSAN)
    void* tsan_fiber = nullptr;
#endif
  };
  // Ample for a scenario's few calls, and small: ASan's swapcontext clears the shadow of
  // the whole target stack on every switch (with 1 MiB the ASan run took 79 s).
  static constexpr std::size_t stack_size = 64 << 10;

  scheduler() = default;
  scheduler(const scheduler&) = delete;
  scheduler& operator=(const scheduler&) = delete;
  ~scheduler() {
#if defined(VTR_MODEL_TSAN)
    for (auto& t : threads_)
      if (t->tsan_fiber)
        __tsan_destroy_fiber(t->tsan_fiber);
#endif
  }

  // Called by a model thread before each atomic step: lets the scheduler pick who runs.
  void yield() {
    if (self < 0)
      return; // set-up and checks outside the model threads are not scheduled
    to_scheduler(*threads_[static_cast<std::size_t>(self)], false);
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
      fns_.clear();
      auto check = body(*this);
      current = this;
      // One fiber per model thread, started at its first step; the stacks are reused.
      while (threads_.size() < fns_.size()) {
        threads_.push_back(std::make_unique<thread_state>());
        threads_.back()->stack = std::make_unique<std::byte[]>(stack_size);
#if defined(VTR_MODEL_TSAN)
        threads_.back()->tsan_fiber = __tsan_create_fiber(0);
#endif
      }
      for (std::size_t i = 0; i < fns_.size(); ++i)
        prepare(*threads_[i]);
      const std::size_t n = fns_.size();
      std::size_t step = 0;
      std::size_t last = ~std::size_t{0}; // the thread that took the previous step
      unsigned preemptions = 0;
      for (;;) {
        // The options, in order: the running thread goes on (free); another thread takes
        // over, which preempts it (counted, at most `preemption_bound`) unless it has
        // finished or never started.
        std::vector<std::size_t> options;
        const bool running = last < n && !threads_[last]->finished;
        if (running)
          options.push_back(last);
        if (!running || preemptions < preemption_bound)
          for (std::size_t i = 0; i < n; ++i)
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
        run(pick); // until its next scheduling point or its end
      }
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

  void spawn(std::function<void()> f) { fns_.push_back(std::move(f)); }

private:
  // A fresh context on the thread's stack, entering entry() at its first step. Not
  // inlined, nor run() and to_scheduler(): getcontext and swapcontext return twice, which
  // would put explore()'s locals at risk (-Wclobbered).
  [[gnu::noinline]] static void prepare(thread_state& t) {
    t.finished = false;
    t.stores.clear();
#if defined(VTR_MODEL_ASAN)
    // The last run's frames left where its fiber switched away for good (entry() and
    // to_scheduler(), at the top of the stack; every other frame returned). Not the whole
    // stack: its shadow, once per fiber per schedule, made the ASan run take minutes.
    constexpr std::size_t top = 16 << 10;
    __asan_unpoison_memory_region(t.stack.get() + stack_size - top, top);
#endif
    getcontext(&t.ctx);
    t.ctx.uc_stack.ss_sp = t.stack.get();
    t.ctx.uc_stack.ss_size = stack_size;
    t.ctx.uc_link = nullptr;
    makecontext(&t.ctx, &scheduler::entry, 0);
  }
  // The scheduler's side of a switch: model thread `i` runs until it yields or ends.
  [[gnu::noinline]] void run(std::size_t i) {
    auto& t = *threads_[i];
    self = static_cast<int>(i);
    store_buffer = &t.stores;
#if defined(VTR_MODEL_ASAN)
    __sanitizer_start_switch_fiber(&main_fake_stack_, t.stack.get(), stack_size);
#endif
#if defined(VTR_MODEL_TSAN)
    __tsan_switch_to_fiber(t.tsan_fiber, 0);
#endif
    swapcontext(&main_ctx_, &t.ctx);
#if defined(VTR_MODEL_ASAN)
    __sanitizer_finish_switch_fiber(main_fake_stack_, nullptr, nullptr);
#endif
    self = -1;
    store_buffer = &outside_buffer;
  }
  // A model thread's side: back to the scheduler, for good when it has finished.
  [[gnu::noinline]] void to_scheduler(thread_state& t, bool finished) {
#if defined(VTR_MODEL_ASAN)
    __sanitizer_start_switch_fiber(finished ? nullptr : &t.fake_stack, main_stack_bottom_,
                                   main_stack_size_);
#endif
#if defined(VTR_MODEL_TSAN)
    __tsan_switch_to_fiber(main_tsan_fiber_, 0);
#endif
    swapcontext(&t.ctx, &main_ctx_);
#if defined(VTR_MODEL_ASAN)
    __sanitizer_finish_switch_fiber(t.fake_stack, nullptr, nullptr);
#endif
    (void)finished;
  }
  static void entry() {
    scheduler& s = *current;
    const auto i = static_cast<std::size_t>(self);
#if defined(VTR_MODEL_ASAN)
    __sanitizer_finish_switch_fiber(nullptr, &s.main_stack_bottom_, &s.main_stack_size_);
#endif
    s.fns_[i]();
    drain_stores(); // a thread's stores reach memory by its end
    s.threads_[i]->finished = true;
    s.to_scheduler(*s.threads_[i], true); // never resumed
  }

  std::vector<std::unique_ptr<thread_state>> threads_;
  std::vector<std::function<void()>> fns_;
  ucontext_t main_ctx_{};
#if defined(VTR_MODEL_ASAN)
  void* main_fake_stack_ = nullptr;
  const void* main_stack_bottom_ = nullptr;
  std::size_t main_stack_size_ = 0;
#endif
#if defined(VTR_MODEL_TSAN)
  void* main_tsan_fiber_ = __tsan_get_current_fiber();
#endif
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
    for (auto it = store_buffer->rbegin(); it != store_buffer->rend(); ++it)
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
    store_buffer->push_back(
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
