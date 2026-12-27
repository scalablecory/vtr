// An object with a run() that others wait beside: the base of machine_name on every network, and
// of net-config's address classes. A program does not name it; it calls what it finds in them.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::net {

// Wakes every waiter, who then looks for himself.
inline void wake_all(sync::event& changed) noexcept {
  changed.set();
  changed.reset();
}

// The base of an object with a run(). Any number of tasks may wait, each for as long as it
// likes. Nothing is remembered for them: each looks at the present state, so a change is not
// lost, and one that was undone before the waiter ran is not told. All ends when run() does.
class run_waits {
public:
  run_waits(const run_waits&) = delete;
  run_waits& operator=(const run_waits&) = delete;

protected:
  explicit run_waits(exec::executor& loop) noexcept : loop_(&loop), changed_(loop) {}
  // The first thing of an object to be made, so a config that is not valid touches nothing.
  // Throws: `invalid_argument` for one.
  template <class Config>
  run_waits(exec::executor& loop, const Config& config) : run_waits(loop) {
    if (!config.valid())
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  }
  ~run_waits() = default;

  // Lives as long as a run() does, however it ends. Afterwards every wait ends.
  class running {
  public:
    explicit running(run_waits& self) noexcept : self_(&self) {
      self_->running_ = true;
      wake_all(self_->changed_);
    }
    running(const running&) = delete;
    running& operator=(const running&) = delete;
    ~running() {
      self_->running_ = false;
      ++self_->ends_;
      wake_all(self_->changed_);
    }

  private:
    run_waits* self_;
  };
  [[nodiscard]] bool is_running() const noexcept { return running_; }
  [[nodiscard]] exec::executor& loop() const noexcept { return *loop_; }
  // Pulsed (wake_all) whenever a waiter may find something new.
  [[nodiscard]] sync::event& changed() noexcept { return changed_; }

  // Taken by a waiter when it begins: has a run() ended since, or before without another?
  struct run_mark {
    std::uint32_t ends;
    bool over; // a run() has ended, and none has begun since
  };
  [[nodiscard]] run_mark mark() const noexcept { return {ends_, ends_ != 0 && !running_}; }
  [[nodiscard]] bool ended_since(const run_mark& before) const noexcept {
    return before.over || ends_ != before.ends;
  }

private:
  exec::executor* loop_;
  sync::event changed_;    // never stays set
  std::uint32_t ends_ = 0; // how many run()s have ended
  bool running_ = false;
};

// The base of an object `Self` whose now() gives a `State` that can be compared.
template <class Self, class State>
class state_waits : public run_waits {
public:
  // Until the state is another than `seen`, in any part, and gives it. `canceled` when `stop`
  // is, or when run() has ended. Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<State>> wait_for_change(State seen, io::cancel_token stop = {}) {
    const run_mark before = mark();
    while (true) {
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      const State state = self().now();
      if (!(state == seen))
        co_return state;
      if (ended_since(before))
        co_return std::unexpected(io::error::canceled);
      (void)co_await changed().wait(stop);
    }
  }

protected:
  using run_waits::run_waits;
  ~state_waits() = default;
  [[nodiscard]] const Self& self() const noexcept { return static_cast<const Self&>(*this); }
};

} // namespace vtr::net
