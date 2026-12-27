// Who may use a drive next: the calls on it wait for one another, in the order in which they came.
// A waiter lies in the frame of the coroutine that waits, so waiting takes no memory of its own.
//
// There is no executor here: the end of a call resumes the next waiter itself. That one runs up to
// its first request to the device before the finished call returns to its caller.
#pragma once

#include <coroutine>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::drive {

// Its destructor panics while a call waits.
class turns {
  struct waiter : auto_unlink_hook { // its coroutine may be destroyed while it waits
    std::coroutine_handle<> handle;
    io::cancel_token stop;
  };

public:
  // Whether a call runs.
  [[nodiscard]] bool taken() const noexcept { return taken_; }
  // Whether nobody is here: no call runs or waits, and none is being resumed by the one before it.
  // A drive may be destroyed only then.
  [[nodiscard]] bool idle() const noexcept { return !taken_ && !leaving_ && waiting_.empty(); }

  // What wait() gives, to be awaited where it is.
  class [[nodiscard]] awaiter {
  public:
    awaiter(turns& of, io::cancel_token stop) noexcept : of_(&of) { mine_.stop = stop; }
    awaiter(const awaiter&) = delete;
    awaiter& operator=(const awaiter&) = delete;
    bool await_ready() const noexcept { return !of_->taken_ || mine_.stop.requested(); }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      mine_.handle = handle;
      of_->waiting_.push_back(mine_);
    }
    bool await_resume() const noexcept { return !mine_.stop.requested(); }

  private:
    turns* of_;
    waiter mine_;
  };
  // Waits until no call runs. The await gives false when `stop` was requested: at once, or when the
  // call that runs then has ended. After true, take() before the next await.
  awaiter wait(io::cancel_token stop = {}) noexcept { return {*this, stop}; }

  // A call begins. No other may run.
  void take() noexcept {
    VTR_ASSERT(!taken_);
    taken_ = true;
  }
  // It ends. Those that were asked to stop go first, then the oldest, which takes its turn or
  // leaves it to the one behind it.
  void leave() noexcept {
    taken_ = false;
    if (leaving_)
      return; // a call that this one resumed has ended already: the loop below goes on
    leaving_ = true;
    while (waiter* const next = stopped())
      resume(*next);
    while (!taken_ && !waiting_.empty())
      resume(waiting_.front());
    leaving_ = false;
  }

private:
  waiter* stopped() noexcept {
    for (waiter& one : waiting_)
      if (one.stop.requested())
        return &one;
    return nullptr;
  }
  static void resume(waiter& one) noexcept {
    intrusive_list<waiter>::erase(one);
    one.handle.resume();
  }

  intrusive_list<waiter> waiting_;
  bool taken_ = false;
  bool leaving_ = false; // leave() resumes waiters
};

} // namespace vtr::drive
