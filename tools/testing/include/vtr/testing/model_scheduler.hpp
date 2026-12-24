// The scheduler of the interleaving checker (model.hpp says what the checker covers).
//
// The model threads are fibers on the test's one OS thread: a step is a context switch, not a
// handoff between OS threads, whose cost would follow the machine's load. On x86-64 and
// AArch64 the switch is vtr_model_switch (src/model_switch.cpp), which saves registers only;
// elsewhere it is ucontext's, whose swapcontext also sets the signal mask, a system call at
// every step. The switches are annotated for ASan and TSan, which otherwise lose track of the
// stack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <utility>
#include <vector>

#if (defined(__x86_64__) || defined(__aarch64__)) && !defined(_WIN32)
#define VTR_MODEL_OWN_SWITCH 1
// Saves the running context's registers on its stack and its stack pointer in *from, then
// resumes the context whose stack pointer is `to` (src/model_switch.cpp).
extern "C" void vtr_model_switch(void** from, void* to);
#else
#include <ucontext.h>
#endif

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

namespace vtr::testing::model {

class scheduler;
inline scheduler* current = nullptr;
inline int self = -1; // the model thread running now, -1 for the test itself

// How often an atomic of the model has changed value: what a thread in pause() waits for.
inline std::uint64_t memory_changes = 0;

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
  for (const auto& one : *store_buffer) {
    one.apply(one.where, one.bits);
    ++memory_changes;
  }
  store_buffer->clear();
}

// Runs a scenario once per schedule of its threads. One at a time in a process.
class scheduler {
public:
  // Ample for a scenario's few calls, and small: under ASan each run clears the shadow of
  // the whole stack of each fiber.
  static constexpr std::size_t stack_size = 64 << 10;

  // One model thread: its fiber, and what the search knows of it.
  struct thread_state {
#if defined(VTR_MODEL_OWN_SWITCH)
    void* sp = nullptr; // where its registers are saved while it does not run
#else
    ucontext_t ctx{};
#endif
    std::vector<std::byte> stack = std::vector<std::byte>(stack_size);
    std::vector<pending_store> stores;
    bool finished = false;
    bool paused = false;              // in pause()
    std::uint64_t resumed_change = 0; // memory_changes when it last left pause()
#if defined(VTR_MODEL_ASAN)
    void* fake_stack = nullptr;
#endif
#if defined(VTR_MODEL_TSAN)
    void* tsan_fiber = nullptr;
#endif
  };

  scheduler() = default;
  scheduler(const scheduler&) = delete;
  scheduler& operator=(const scheduler&) = delete;
  ~scheduler() {
#if defined(VTR_MODEL_TSAN)
    for (auto& t : threads_)
      if (t.tsan_fiber)
        __tsan_destroy_fiber(t.tsan_fiber);
#endif
  }

  // Called by a model thread before each atomic step: lets the scheduler pick who runs.
  void yield() {
    if (self < 0)
      return; // set-up and checks outside the model threads are not scheduled
    to_scheduler(threads_[static_cast<std::size_t>(self)], false);
  }

  // Called in the body of a loop that waits for another thread: this one runs again only
  // once an atomic has changed value since it last left pause(). So a waiting loop has a
  // bounded number of schedules, and threads that all wait on each other are a violation.
  void pause() {
    if (self < 0)
      return;
    auto& t = threads_[static_cast<std::size_t>(self)];
    drain_stores(); // memory gets them in the end, however long the loop goes on
    t.paused = true;
    to_scheduler(t, false);
    t.resumed_change = memory_changes;
  }

  // Runs `body` once per schedule. `body(sched)` adds threads with spawn() and returns a
  // check to run after they have all finished (it returns false on a violation). Stops at the
  // first violation, which `out_violation` reports, and returns the number of runs. `body`
  // must take the same steps each time it meets the same schedule, whatever addresses the
  // allocator gives it: a run that can be seen to differ aborts.
  template <class Body>
  std::uint64_t explore(Body&& body, std::uint64_t max_runs, bool* out_violation) {
    std::vector<std::pair<std::size_t, std::size_t>> path; // (choice, options) per step
    std::uint64_t runs = 0;
    *out_violation = false;
    for (;;) {
      ++runs;
      fns_.clear();
      auto check = body(*this);
      current = this;
      // One fiber per model thread, started at its first step; the stacks are reused.
      while (threads_.size() < fns_.size()) {
        threads_.emplace_back();
#if defined(VTR_MODEL_TSAN)
        threads_.back().tsan_fiber = __tsan_create_fiber(0);
#endif
      }
      for (std::size_t i = 0; i < fns_.size(); ++i)
        prepare(threads_[i]);
      const std::size_t count = fns_.size();
      std::size_t step = 0;
      std::size_t last = ~std::size_t{0}; // the thread that took the previous step
      unsigned preemptions = 0;
      for (;;) {
        // The options, in order: the running thread goes on (free); another thread takes
        // over, which preempts it (counted, at most `preemption_bound`) unless it has
        // finished, waits in pause() or never started.
        std::vector<std::size_t> options;
        const bool running = last < count && can_run(threads_[last]);
        if (running)
          options.push_back(last);
        if (!running || preemptions < preemption_bound)
          for (std::size_t i = 0; i < count; ++i)
            if (can_run(threads_[i]) && i != last)
              options.push_back(i);
        if (options.empty())
          break;
        if (step == path.size())
          path.emplace_back(0, options.size());
        else if (path[step].second != options.size())
          differs();
        const std::size_t pick = options[path[step].first];
        if (running && pick != last)
          ++preemptions;
        last = pick;
        ++step;
        run(pick); // until its next scheduling point or its end
      }
      current = nullptr;
      bool stuck = false; // a thread waits for a change nobody is left to make
      for (std::size_t i = 0; i < count; ++i)
        stuck = stuck || !threads_[i].finished;
      if (stuck || !check()) {
        *out_violation = true;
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

  // Adds a model thread to the run being set up.
  void spawn(std::function<void()> work) { fns_.push_back(std::move(work)); }

private:
  [[noreturn]] static void differs() {
    std::fputs("a model scenario took other steps when it was run again\n", stderr);
    std::abort();
  }
  static bool can_run(const thread_state& t) noexcept {
    return !t.finished && (!t.paused || t.resumed_change != memory_changes);
  }
  // A fresh context on the thread's stack, entering entry() at its first step. Not
  // inlined, nor run() and to_scheduler(): a switch returns on another stack, and with
  // ucontext getcontext and swapcontext return twice, which would put explore()'s locals at
  // risk (-Wclobbered).
  [[gnu::noinline]] static void prepare(thread_state& t) {
    t.finished = t.paused = false;
    t.resumed_change = memory_changes;
    t.stores.clear();
#if defined(VTR_MODEL_ASAN)
    // The last run's frames left where its fiber switched away for good, and their redzones:
    // nothing else clears a fiber's stack between runs.
    __asan_unpoison_memory_region(t.stack.data(), stack_size);
#endif
#if defined(VTR_MODEL_OWN_SWITCH)
    // The frame vtr_model_switch resumes: saved registers of zero and entry() as the address
    // to return to, at the 16-byte aligned top of the stack.
    const auto top =
        reinterpret_cast<std::uintptr_t>(t.stack.data() + stack_size) & ~std::uintptr_t{15};
#if defined(__x86_64__)
    // r15 r14 r13 r12 rbx rbp, entry(), and a null return address above it: entry() starts
    // with the stack pointer 8 past a multiple of 16, as after a call.
    constexpr std::size_t words = 8, resume_at = 6;
#else
    // x19 to x28, x29 (a null frame pointer ends a backtrace), x30, then d8 to d15.
    constexpr std::size_t words = 20, resume_at = 11;
#endif
    void** const frame = reinterpret_cast<void**>(top) - words;
    for (std::size_t i = 0; i < words; ++i)
      frame[i] = nullptr;
    frame[resume_at] = reinterpret_cast<void*>(&scheduler::entry);
    t.sp = frame;
#else
    getcontext(&t.ctx);
    t.ctx.uc_stack.ss_sp = t.stack.data();
    t.ctx.uc_stack.ss_size = stack_size;
    t.ctx.uc_link = nullptr;
    makecontext(&t.ctx, &scheduler::entry, 0);
#endif
  }
  // The scheduler's side of a switch: model thread `i` runs until it yields or ends.
  [[gnu::noinline]] void run(std::size_t i) {
    auto& t = threads_[i];
    self = static_cast<int>(i);
    t.paused = false;
    store_buffer = &t.stores;
#if defined(VTR_MODEL_ASAN)
    __sanitizer_start_switch_fiber(&main_fake_stack_, t.stack.data(), stack_size);
#endif
#if defined(VTR_MODEL_TSAN)
    __tsan_switch_to_fiber(t.tsan_fiber, 0);
#endif
#if defined(VTR_MODEL_OWN_SWITCH)
    vtr_model_switch(&main_sp_, t.sp);
#else
    swapcontext(&main_ctx_, &t.ctx);
#endif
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
#if defined(VTR_MODEL_OWN_SWITCH)
    vtr_model_switch(&t.sp, main_sp_);
#else
    swapcontext(&t.ctx, &main_ctx_);
#endif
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
    s.threads_[i].finished = true;
    s.to_scheduler(s.threads_[i], true); // never resumed
  }

  std::deque<thread_state> threads_;       // never moved: a context holds its own address
  std::vector<std::function<void()>> fns_; // the run's threads, in spawn order
#if defined(VTR_MODEL_OWN_SWITCH)
  void* main_sp_ = nullptr; // the test's stack while a model thread runs
#else
  ucontext_t main_ctx_{};
#endif
#if defined(VTR_MODEL_ASAN)
  void* main_fake_stack_ = nullptr;
  const void* main_stack_bottom_ = nullptr;
  std::size_t main_stack_size_ = 0;
#endif
#if defined(VTR_MODEL_TSAN)
  void* main_tsan_fiber_ = __tsan_get_current_fiber();
#endif
};

} // namespace vtr::testing::model
