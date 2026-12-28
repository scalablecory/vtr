// A doorbell of a simulated world, for sync::mailbox and sync::workers in a composition's twin
// (decision 0283). There are no threads here: a task rings it, and the task that waits goes on
// at an event of the same virtual time.
#pragma once

#include <coroutine>
#include <utility>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

// uring::doorbell's and iocp::doorbell's counterpart. The world outlives it.
class doorbell {
  struct state {
    world* on;
    std::coroutine_handle<> waiter{}; // null while nobody waits
    bool rung = false;                // since the last wait
    bool coming = false;              // the event that wakes the waiter is scheduled
    unsigned holders = 1;             // the doorbell, its waits, and an event still to come
  };
  // One holder of the state. An event can outlive the doorbell, and be destroyed unrun with
  // its world.
  class shared_state {
  public:
    explicit shared_state(world& on) : at_(new state{&on}) {}
    shared_state(const shared_state& other) noexcept : at_(other.at_) { ++at_->holders; }
    shared_state(shared_state&& other) noexcept : at_(std::exchange(other.at_, nullptr)) {}
    shared_state& operator=(shared_state other) noexcept {
      std::swap(at_, other.at_);
      return *this;
    }
    ~shared_state() {
      if (at_ && --at_->holders == 0)
        delete at_;
    }
    state* operator->() const noexcept { return at_; }

  private:
    state* at_; // null after a move
  };

public:
  // sync::workers then runs its jobs on the loop, and mailbox::start refuses.
  static constexpr bool without_threads = true;

  explicit doorbell(world& on) : state_(on) {}
  doorbell(doorbell&&) noexcept = default;
  doorbell& operator=(doorbell&&) noexcept = default;

  // A task of the world's loop.
  void ring() noexcept {
    state_->rung = true;
    if (state_->waiter)
      come(state_);
  }

  // Until it has rung since the last wait; one wait at a time.
  class [[nodiscard]] wait_awaiter {
  public:
    explicit wait_awaiter(shared_state bell) noexcept : bell_(std::move(bell)) {}
    wait_awaiter(const wait_awaiter&) = delete;
    wait_awaiter& operator=(const wait_awaiter&) = delete;
    ~wait_awaiter() { bell_->waiter = {}; }
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> waiter) const noexcept {
      bell_->waiter = waiter;
      if (bell_->rung)
        come(bell_);
    }
    bool await_resume() const noexcept { return true; }

  private:
    shared_state bell_;
  };
  wait_awaiter wait() noexcept { return wait_awaiter(state_); }

private:
  static void come(const shared_state& bell) noexcept {
    if (std::exchange(bell->coming, true))
      return;
    bell->on->after({}, [bell] {
      bell->coming = false;
      if (!bell->waiter) // it was destroyed meanwhile; the ring stays for the next one
        return;
      bell->rung = false;
      std::exchange(bell->waiter, {}).resume();
    });
  }
  shared_state state_;
};

inline doorbell doorbell_for(world& on) { return doorbell(on); }

} // namespace vtr::sim
