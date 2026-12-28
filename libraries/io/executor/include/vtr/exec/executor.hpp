// Single-core cooperative executor (decision 0016).
//
// The executor owns a FIFO ready queue of intrusive schedule nodes and an intrusive timer
// heap (decision 0093: arming cannot fail). It does no I/O itself: event_loop() drives it together
// with I/O sources (an io_uring ring, the native platform, the simulator, a protocol stack).
// Everything here is single-core: no atomics, no locks. Completion handoff from interrupt handlers
// goes through the platform's event source, never through the executor.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/core/intrusive.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::exec {

// A resumption request. Lives in an awaiter (inside the suspended coroutine's frame), so
// queueing never allocates. Contract: a node is never destroyed while posted; an awaiter
// that may be destroyed with its node posted (its coroutine frame destroyed after it was
// woken, before it ran) takes it back with executor::unpost in its destructor, as every
// awaiter here does.
struct schedule_node : queue_hook {
  schedule_node() noexcept = default;
  schedule_node(const schedule_node&) = delete;
  schedule_node& operator=(const schedule_node&) = delete;
  ~schedule_node() { VTR_ASSERT(!queued()); }
  std::coroutine_handle<> handle{};
};

// A timer with a callback, run from the executor when due. The callback must not resume
// coroutines inline; it posts them (or requests cancellation).
struct timer : time::timer_node {
  void (*on_fire)(timer* self) noexcept = nullptr;
};

struct executor_stats {
  std::uint64_t resumed = 0;
  std::uint64_t timers_fired = 0;
  std::uint64_t loop_iterations = 0;
  std::uint64_t idle_waits = 0;
  std::size_t ready_high_water = 0;
  std::size_t live_tasks = 0;
  std::uint64_t stalls = 0; // resumptions longer than the stall threshold
  time::duration longest_resume{};
  std::uint64_t timers_armed = 0; // heap insertions (each is paid again by its removal)
};

class executor {
  friend class quiet_timer; // which armed_timers() leaves out

public:
  // The clock, or what has one (a simulated world, a board's machine), outlives the executor.
  explicit executor(time::clock_ref clock) noexcept : clock_(clock) {}
  template <time::clock Clock>
    requires(!std::same_as<std::remove_cv_t<Clock>, time::clock_ref> &&
             !std::same_as<std::remove_cv_t<Clock>, executor>)
  explicit executor(Clock& clock) noexcept : clock_(clock) {}
  executor(const executor&) = delete;
  executor& operator=(const executor&) = delete;
  // A timer still armed belongs to a task still suspended: it would disarm into freed
  // memory when that task is resumed or destroyed (exec::drain before destroying).
  ~executor() { VTR_ASSERT(ready_.empty() && timers_.empty()); }

  [[nodiscard]] time::instant now() const noexcept { return clock_.now(); }

  // --- ready queue -----------------------------------------------------------------
  void post(schedule_node& n) noexcept {
    VTR_ASSERT(!n.queued()); // posted twice: the coroutine would be resumed twice
    ready_.push(n);
    if (++ready_count_ > stats_.ready_high_water)
      stats_.ready_high_water = ready_count_;
  }
  // Takes back a posted node that will not be resumed (its coroutine is being destroyed).
  // O(ready queue); false if it was not posted.
  bool unpost(schedule_node& n) noexcept {
    if (!ready_.remove(n))
      return false;
    --ready_count_;
    return true;
  }
  [[nodiscard]] bool has_ready() const noexcept { return !ready_.empty(); }

  // Resumes at most `budget` queued coroutines (FIFO), and stops before the second turn of
  // one that yielded. Returns how many ran.
  std::size_t run_ready(std::size_t budget) noexcept {
    if (ready_.empty() || budget == 0)
      return 0;
    std::size_t n = 0;
    do {
      schedule_node* node = ready_.pop();
      --ready_count_;
      ++n;
      resume(node->handle);
    } while (!ready_.empty() && n < budget && stats_.resumed != look_after_);
    return n;
  }

  // --- timers ----------------------------------------------------------------------
  // Arming cannot fail: the timer heap is intrusive, its links in `t` (decision 0093).
  void arm(timer& t, time::instant when) noexcept {
    t.when = when;
    timers_.insert(t);
    ++stats_.timers_armed;
  }
  void disarm(timer& t) noexcept {
    if (t.armed())
      timers_.erase(t);
  }
  [[nodiscard]] time::instant next_timer() const noexcept { return timers_.next(); }
  // But for the quiet ones (vtr/exec/quiet_timer.hpp).
  [[nodiscard]] std::size_t armed_timers() const noexcept { return timers_.size(); }
  std::size_t fire_timers() noexcept {
    std::size_t n = 0;
    const time::instant t = now();
    while (auto* node = timers_.pop_expired(t)) {
      ++n;
      auto* tm = static_cast<timer*>(node);
      tm->on_fire(tm);
    }
    stats_.timers_fired += n;
    return n;
  }

  // --- awaitables ------------------------------------------------------------------
  // Requeues the caller behind everything already ready, and has the loop look at the clock
  // and its sources before the caller's next turn: a task that computes in steps and yields
  // between them delays a timer or a socket by two steps at most, and so does each other
  // task that does the same (loop_config::ready_budget bounds one pass).
  struct yield_awaiter {
    executor* ex;
    schedule_node node{};
    ~yield_awaiter() { ex->unpost(node); } // destroyed while requeued
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      node.handle = h;
      if (ex->look_after_ < ex->stats_.resumed) // no earlier yield is still to be served
        ex->look_after_ = ex->stats_.resumed + ex->ready_count_;
      ex->post(node);
    }
    void await_resume() const noexcept {}
  };
  yield_awaiter yield() noexcept { return {this}; }

  // Suspends until `when` (or cancellation). Result: success or error::canceled.
  class sleep_awaiter : timer, io::cancel_registration {
  public:
    sleep_awaiter(executor& ex, time::instant at, io::cancel_token t) noexcept
        : ex_(&ex), token_(t) {
      when = at;
      on_fire = &fired;
    }
    sleep_awaiter(const sleep_awaiter&) = delete;
    ~sleep_awaiter() {
      unregister();
      ex_->disarm(*this);
      ex_->unpost(node_); // destroyed after it fired (or was canceled), before it ran
    }
    bool await_ready() noexcept {
      if (token_.requested()) {
        result_ = std::unexpected(io::error::canceled);
        return true;
      }
      return when <= ex_->now();
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      node_.handle = h;
      ex_->arm(*this, when);
      token_.register_callback(*this, &canceled);
    }
    io::result<void> await_resume() noexcept {
      unregister();
      return result_;
    }

  private:
    static void fired(timer* t) noexcept {
      auto* self = static_cast<sleep_awaiter*>(t);
      self->ex_->post(self->node_);
    }
    static void canceled(io::cancel_registration* r) noexcept {
      auto* self = static_cast<sleep_awaiter*>(r);
      if (self->armed()) {
        self->ex_->disarm(*self);
        self->result_ = std::unexpected(io::error::canceled);
        self->ex_->post(self->node_);
      }
    }
    executor* ex_;
    io::cancel_token token_;
    schedule_node node_{};
    io::result<void> result_{};
  };
  sleep_awaiter sleep_until(time::instant when, io::cancel_token t = {}) noexcept {
    return {*this, when, t};
  }
  sleep_awaiter sleep_for(time::duration d, io::cancel_token t = {}) noexcept {
    return {*this, now() + d, t};
  }

  // Requests cancellation of `src` at `when` unless destroyed first (deadlines/timeouts).
  class deadline : timer {
  public:
    using lives_on_network = void; // as its executor may: net::needs_network
    deadline(executor& ex, io::cancel_source& src, time::instant at) noexcept
        : ex_(&ex), src_(&src) {
      on_fire = &fired;
      ex.arm(*this, at);
    }
    deadline(const deadline&) = delete;
    ~deadline() { ex_->disarm(*this); }
    [[nodiscard]] bool expired() const noexcept { return expired_; }

  private:
    static void fired(timer* t) noexcept {
      auto* self = static_cast<deadline*>(t);
      self->expired_ = true;
      self->src_->request_cancel();
    }
    executor* ex_;
    io::cancel_source* src_;
    bool expired_ = false;
  };

  // --- tasks -----------------------------------------------------------------------
  // Starts a detached task now (it runs until its first suspension). The frame of the
  // starter comes from the default frame allocator. An exception that leaves the task
  // panics, naming it by `name` (a string that outlives the task, or null) and the
  // exception's type (decision 0096 item 6): a service loop catches its failures itself.
  // False when the starter's frame was refused (out of memory, decision 0124): the task is
  // destroyed unstarted. A caller that hands a task a reference relies on the start being
  // now: the task moves what it was given before its first suspension.
  // Right for a task that ends by itself and catches what it throws. One that has to be
  // stopped, or whose failure somebody should hear of, starts in exec::with_scope
  // (vtr/exec/with_scope.hpp).
  bool spawn(task<void> t, const char* name = nullptr) noexcept {
    ++stats_.live_tasks;
    if (start_detached(std::move(t), &spawn_hook_, name)) [[likely]]
      return true;
    --stats_.live_tasks;
    return false;
  }

  // --- diagnostics -----------------------------------------------------------------
  // A resumption that runs longer than `threshold` counts as a stall; if `hook` is set it is
  // called with the duration (stall detection for cooperative code that does not yield).
  // What a task does before its first suspension is not a resumption and is not counted: it
  // runs inside spawn, scope.spawn or run. A task that begins with `co_await ex.yield()` is
  // timed from there on.
  void set_stall_threshold(time::duration threshold,
                           void (*hook)(time::duration) noexcept = nullptr) noexcept {
    stall_threshold_ = threshold;
    stall_hook_ = hook;
  }
  [[nodiscard]] const executor_stats& stats() const noexcept { return stats_; }
  executor_stats& mutable_stats() noexcept { return stats_; }

private:
  void resume(std::coroutine_handle<> h) noexcept {
    ++stats_.resumed;
    if (stall_threshold_ == time::duration::max()) {
      h.resume();
      return;
    }
    const time::instant t0 = now();
    h.resume();
    const time::duration d = now() - t0;
    if (d > stats_.longest_resume)
      stats_.longest_resume = d;
    if (d > stall_threshold_) {
      ++stats_.stalls;
      if (stall_hook_)
        stall_hook_(d);
    }
  }

  struct spawn_hook_t : detached_hook {
    executor* ex;
  };
  static void task_done(detached_hook* h) noexcept {
    --static_cast<spawn_hook_t*>(h)->ex->stats_.live_tasks;
  }

  time::clock_ref clock_;
  time::timer_heap timers_;
  intrusive_queue<schedule_node> ready_;
  std::size_t ready_count_ = 0;
  executor_stats stats_{};
  // run_ready ends its pass after the turn that brings stats_.resumed here: the last of those
  // that were ready when a task yielded. A yield sets it once it has been passed. (Behind
  // stats_, whose offsets every timer's code holds in a byte.)
  std::uint64_t look_after_ = 0;
  time::duration stall_threshold_ = time::duration::max();
  void (*stall_hook_)(time::duration) noexcept = nullptr;
  spawn_hook_t spawn_hook_{{&task_done}, this};
};

} // namespace vtr::exec
