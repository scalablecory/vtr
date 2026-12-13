// Single-core cooperative executor (decision 0016).
//
// The executor owns a FIFO ready queue of intrusive schedule nodes and a bounded timer
// heap. It does no I/O itself: event_loop() drives it together with I/O sources (an
// io_uring ring, the native platform, the simulator, a protocol stack). Everything here is
// single-core: no atomics, no locks. Completion handoff from interrupt handlers goes
// through the platform's event source, never through the executor.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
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
  std::size_t timers_high_water = 0;    // most timers armed at once (size the heap above it)
  std::uint64_t timer_arm_failures = 0; // arms refused: the heap was full
  std::uint64_t timers_armed = 0;       // heap insertions (each is paid again by its removal)
};

class executor {
public:
  executor(time::clock_ref clock, std::span<time::timer_node*> timer_storage) noexcept
      : clock_(clock), timers_(timer_storage) {}
  executor(const executor&) = delete;
  executor& operator=(const executor&) = delete;
  // A timer still armed belongs to a task still suspended: it would disarm into freed
  // memory when that task is resumed or destroyed (exec::drain before destroying). So does
  // a task still waiting for room in the timer heap.
  ~executor() { VTR_ASSERT(ready_.empty() && timers_.size() == 0 && room_waiters_.empty()); }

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

  // Resumes at most `budget` queued coroutines (FIFO). Returns how many ran.
  std::size_t run_ready(std::size_t budget) noexcept {
    std::size_t n = 0;
    while (n < budget) {
      schedule_node* node = ready_.pop();
      if (!node)
        break;
      --ready_count_;
      ++n;
      resume(node->handle);
    }
    return n;
  }

  // --- timers ----------------------------------------------------------------------
  // False when the timer heap is full.
  [[nodiscard]] bool arm(timer& t, time::instant when) noexcept {
    t.when = when;
    if (!timers_.insert(t)) {
      ++stats_.timer_arm_failures;
      return false;
    }
    ++stats_.timers_armed;
    if (timers_.size() > stats_.timers_high_water)
      stats_.timers_high_water = timers_.size();
    return true;
  }
  [[nodiscard]] std::size_t timer_capacity() const noexcept { return timers_.capacity(); }
  void disarm(timer& t) noexcept {
    if (t.armed()) {
      timers_.erase(t);
      wake_room_waiter();
    }
  }
  [[nodiscard]] time::instant next_timer() const noexcept { return timers_.next(); }
  [[nodiscard]] std::size_t armed_timers() const noexcept { return timers_.size(); }
  std::size_t fire_timers() noexcept {
    std::size_t n = 0;
    const time::instant t = now();
    while (auto* node = timers_.pop_expired(t)) {
      ++n;
      auto* tm = static_cast<timer*>(node);
      tm->on_fire(tm);
      wake_room_waiter();
    }
    stats_.timers_fired += n;
    return n;
  }

  // --- awaitables ------------------------------------------------------------------
  // Requeues the caller behind everything already ready.
  struct yield_awaiter {
    executor* ex;
    schedule_node node{};
    ~yield_awaiter() { ex->unpost(node); } // destroyed while requeued
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      node.handle = h;
      ex->post(node);
    }
    void await_resume() const noexcept {}
  };
  yield_awaiter yield() noexcept { return {this}; }
  yield_awaiter schedule() noexcept { return {this}; }

  // Suspends until `when` (or cancellation). Result: success, error::canceled, or
  // error::no_buffer_space if the timer heap is full.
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
    bool await_suspend(std::coroutine_handle<> h) noexcept {
      node_.handle = h;
      time::instant w = when;
      if (!ex_->arm(*this, w)) {
        result_ = std::unexpected(io::error::no_buffer_space);
        return false;
      }
      token_.register_callback(*this, &canceled);
      return true;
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
    deadline(executor& ex, io::cancel_source& src, time::instant at) noexcept
        : ex_(&ex), src_(&src) {
      on_fire = &fired;
      armed_ok_ = ex.arm(*this, at);
    }
    deadline(const deadline&) = delete;
    // A deadline that could not be armed (the timer heap was full) and whose user never
    // asked active() is a contract violation (io::timer_service): the operation it was
    // meant to bound may wait forever. It panics rather than staying silent.
    ~deadline() {
      VTR_ASSERT(armed_ok_ || checked_);
      ex_->disarm(*this);
    }
    [[nodiscard]] bool active() const noexcept {
      checked_ = true;
      return armed_ok_;
    }
    [[nodiscard]] bool expired() const noexcept { return expired_; }

  private:
    static void fired(timer* t) noexcept {
      auto* self = static_cast<deadline*>(t);
      self->expired_ = true;
      self->src_->request_cancel();
    }
    executor* ex_;
    io::cancel_source* src_;
    bool armed_ok_ = false;
    bool expired_ = false;
    mutable bool checked_ = false; // active() was asked
  };

  // A room_awaiter's link in the queue of waiters for a timer slot.
  struct room_hook : queue_hook {};

  // Suspends until the timer heap has a free slot, or cancellation (error::canceled);
  // ready at once when it has one. The wake source for a wait whose timer was refused
  // (io::backoff_until): a slot frees when a timer fires or is disarmed, and that wakes
  // one waiter (FIFO), with no timer of its own and no polling. A woken waiter is not
  // promised the slot (whatever runs first may arm into it): it arms and, refused again,
  // waits again. One destroyed after it was woken, before it ran, passes the wake on.
  class room_awaiter : public room_hook, io::cancel_registration {
  public:
    room_awaiter(executor& ex, io::cancel_token t) noexcept : ex_(&ex), token_(t) {}
    room_awaiter(const room_awaiter&) = delete;
    room_awaiter& operator=(const room_awaiter&) = delete;
    ~room_awaiter() {
      unregister();
      ex_->room_waiters_.remove(*this);
      if (ex_->unpost(node_) && woken_)
        ex_->wake_room_waiter();
    }
    bool await_ready() noexcept {
      if (token_.requested()) {
        result_ = std::unexpected(io::error::canceled);
        return true;
      }
      return ex_->timers_.size() < ex_->timers_.capacity();
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      node_.handle = h;
      ex_->room_waiters_.push(*this);
      token_.register_callback(*this, &canceled);
    }
    io::result<void> await_resume() noexcept {
      unregister();
      return result_;
    }

  private:
    friend class executor;
    static void canceled(io::cancel_registration* r) noexcept {
      auto* self = static_cast<room_awaiter*>(r);
      if (self->ex_->room_waiters_.remove(*self)) {
        self->result_ = std::unexpected(io::error::canceled);
        self->ex_->post(self->node_);
      }
    }
    executor* ex_;
    io::cancel_token token_;
    schedule_node node_{};
    io::result<void> result_{};
    bool woken_ = false; // by a freed slot (not by cancellation)
  };
  room_awaiter wait_timer_room(io::cancel_token t = {}) noexcept { return {*this, t}; }
  [[nodiscard]] bool has_room_waiters() const noexcept { return !room_waiters_.empty(); }

  // --- tasks -----------------------------------------------------------------------
  // Starts a detached task now (it runs until its first suspension). The frame of the
  // starter comes from the default frame allocator.
  void spawn(task<void> t) noexcept {
    ++stats_.live_tasks;
    start_detached(std::move(t), &spawn_hook_);
  }

  // --- diagnostics -----------------------------------------------------------------
  // A resumption that runs longer than `threshold` counts as a stall; if `hook` is set it is
  // called with the duration (stall detection for cooperative code that does not yield).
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

  // A slot of the timer heap freed: the first task waiting for one is posted.
  void wake_room_waiter() noexcept {
    if (room_waiters_.empty())
      return;
    room_awaiter* w = room_waiters_.pop();
    w->unregister();
    w->woken_ = true;
    post(w->node_);
  }

  time::clock_ref clock_;
  time::timer_heap timers_;
  intrusive_queue<room_awaiter, room_hook> room_waiters_;
  intrusive_queue<schedule_node> ready_;
  std::size_t ready_count_ = 0;
  executor_stats stats_{};
  time::duration stall_threshold_ = time::duration::max();
  void (*stall_hook_)(time::duration) noexcept = nullptr;
  spawn_hook_t spawn_hook_{{&task_done}, this};
};

// Executor with inline timer storage.
template <std::size_t TimerCapacity = 256>
class fixed_executor : public executor {
public:
  explicit fixed_executor(time::clock_ref clock) noexcept
      : executor(clock, std::span<time::timer_node*>(storage_)) {}

private:
  time::timer_node* storage_[TimerCapacity]{};
};

} // namespace vtr::exec
