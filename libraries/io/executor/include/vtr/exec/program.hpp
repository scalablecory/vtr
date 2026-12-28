// A program whose other threads wake its loop (decision 0283), for Linux and Windows:
//
//   task<void> show(exec::program& here) {
//     sync::mailbox<reading> readings(here);
//     ...
//   }
//   int main() { exec::run(show); }
//
// It is exec::this_machine with a semaphore in place of the sleep. A program with sockets has
// its network, ring or port instead, which other threads can wake as well. One without other
// threads takes an exec::executor& and pays for none of this.
//
// When every task waits, no timer is set and no doorbell can ring any more, it panics, as
// this_machine does.
#pragma once

#include <atomic>
#include <concepts>
#include <coroutine>
#include <semaphore>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/this_machine.hpp>
#include <vtr/time/system_clock.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

namespace detail {

struct program_atomics {
  using flag = std::atomic<bool>;
  using signal = std::binary_semaphore;
};

// The sleep of a loop that looks for work first and sleeps when it found none. Whoever has
// left work for it calls wake() afterwards. `A` is a policy, for a test under a model.
template <class A = program_atomics>
class light_sleep {
public:
  // Any thread.
  void wake() noexcept {
    if (!woken_.exchange(true, std::memory_order_acq_rel))
      signal_.release();
  }
  // The loop's thread: returns after a wake() since the last sleep, or for no reason. What was
  // left before that wake() is found by a look after this. The exchange, and no plain store,
  // since a wake() that comes now must not be the last one that nobody hears.
  void sleep() noexcept {
    signal_.acquire();
    woken_.exchange(false, std::memory_order_acq_rel);
  }
  // The same, for so long at most.
  template <class Duration>
  void sleep_for(Duration most) noexcept {
    if (signal_.try_acquire_for(most))
      woken_.exchange(false, std::memory_order_acq_rel);
  }

private:
  typename A::signal signal_{0};
  typename A::flag woken_{false}; // the signal is given, or about to be
};

} // namespace detail

// See the top of this file. exec::run makes it; it outlives what it runs.
class program : public time::system_clock {
public:
  program() noexcept = default;
  program(const program&) = delete;
  program& operator=(const program&) = delete;

  // While exec::run runs.
  [[nodiscard]] executor& loop() noexcept {
    VTR_ASSERT(loop_ != nullptr);
    return *loop_;
  }

  // What any thread rings, and one task waits for. It goes before its program, when no thread
  // can ring it any more.
  class doorbell {
  public:
    explicit doorbell(program& on) noexcept : on_(&on) {}
    // Moved only before it is rung or waited for.
    doorbell(doorbell&& from) noexcept
        : on_(from.on_), who_(from.who_), can_ring_(from.can_ring_) {}
    doorbell& operator=(doorbell&&) = delete;
    ~doorbell() {
      if (waiter_)
        unlink();
    }

    // Any thread, any time; it cannot fail. Rings before one wait wake it once.
    void ring() noexcept {
      // An exchange, not a store: of two threads that ring before one wait, the loop's take()
      // reads the second's word, and it is to see what the first one wrote too. A store would
      // end the first one's release sequence.
      (void)rung_.exchange(true, std::memory_order_acq_rel);
      on_->sleep_.wake();
    }
    // Asked when the program would sleep for good, on its thread: can a ring still bring
    // something? The answer turns to no only in a coroutine that this bell woke, so that it is
    // asked again. Without this it is always yes.
    void rung_by(void* who, bool (*can_ring)(void* who) noexcept) noexcept {
      who_ = who;
      can_ring_ = can_ring;
    }

    // Until it has rung since the last wait.
    class [[nodiscard]] wait_awaiter {
    public:
      explicit wait_awaiter(doorbell& bell) noexcept : bell_(&bell) {}
      wait_awaiter(const wait_awaiter&) = delete;
      wait_awaiter& operator=(const wait_awaiter&) = delete;
      ~wait_awaiter() {
        if (bell_->waiter_)
          bell_->unlink();
      }
      bool await_ready() const noexcept { return bell_->take(); }
      void await_suspend(std::coroutine_handle<> waiter) const noexcept { bell_->link(waiter); }
      bool await_resume() const noexcept { return true; }

    private:
      doorbell* bell_;
    };
    // The program's thread, one wait at a time.
    wait_awaiter wait() noexcept { return wait_awaiter(*this); }

  private:
    friend program;
    bool take() noexcept {
      return rung_.load(std::memory_order_relaxed) &&
             rung_.exchange(false, std::memory_order_acquire);
    }
    [[nodiscard]] bool may_ring() const noexcept { return can_ring_ == nullptr || can_ring_(who_); }
    void link(std::coroutine_handle<> waiter) noexcept {
      waiter_ = waiter;
      next_ = on_->waiting_;
      on_->waiting_ = this;
    }
    void unlink() noexcept {
      doorbell** at = &on_->waiting_;
      while (*at != this)
        at = &(*at)->next_;
      *at = next_;
      waiter_ = {};
    }

    program* on_;
    doorbell* next_ = nullptr;         // among those that are waited for
    std::coroutine_handle<> waiter_{}; // null while nobody waits
    void* who_ = nullptr;
    bool (*can_ring_)(void*) noexcept = nullptr;
    std::atomic<bool> rung_{false};
  };
  // For sync::mailbox and sync::workers.
  friend doorbell doorbell_for(program& on) noexcept { return doorbell(on); }

  // For the loop (io::blocking_event_source).
  bool poll() noexcept {
    for (doorbell* bell = waiting_; bell != nullptr; bell = bell->next_)
      if (bell->take()) {
        const std::coroutine_handle<> waiter = bell->waiter_;
        bell->unlink();
        waiter.resume(); // the list may be another one now: the next pass looks again
        return true;
      }
    return false;
  }
  void wait(time::instant deadline) noexcept {
    if (deadline != time::instant::max()) {
      sleep_.sleep_for(until(deadline));
      return;
    }
    if (nobody_rings()) [[unlikely]]
      vtr::panic("exec::run: every task waits for something that cannot come");
    sleep_.sleep();
  }

private:
  template <std::invocable<program&> Launch>
    requires(!detail::launches<Launch, this_machine>)
  friend auto run(Launch&& launch);

  [[nodiscard]] bool nobody_rings() const noexcept {
    for (const doorbell* bell = waiting_; bell != nullptr; bell = bell->next_)
      if (bell->may_ring())
        return false;
    return true;
  }
  std::chrono::nanoseconds until(time::instant deadline) const noexcept {
    const time::duration left = deadline - now();
    return std::chrono::nanoseconds(left < longest_sleep ? left.ns : longest_sleep.ns);
  }
  // In pieces, so that no standard library adds a far time to its own clock and overflows.
  static constexpr time::duration longest_sleep = time::hours(24);

  detail::light_sleep<> sleep_;
  doorbell* waiting_ = nullptr;
  executor* loop_ = nullptr;
};

// Runs `launch(here)` and gives what its task returned, as the other runs do (launch.hpp).
// Throws: what launch and its task throw.
template <std::invocable<program&> Launch>
  requires(!detail::launches<Launch, this_machine>)
auto run(Launch&& launch) {
  program here;
  auto with_program = [&](executor& ex) {
    here.loop_ = &ex;
    return launch(here);
  };
  return detail::run_program(here, here, with_program);
}

} // namespace vtr::exec
