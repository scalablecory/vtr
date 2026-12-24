// What the three address objects share: their waits.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// Wakes every waiter, who then looks for himself.
inline void wake_all(sync::event& changed) noexcept {
  changed.set();
  changed.reset();
}

// The base of an address object `Self`, whose now() gives a `State`. Any number of tasks may
// wait, each for as long as it likes. Nothing is remembered for them: each compares the
// present state with what it has seen, so a change is not lost, and one that was undone
// before the waiter ran is not told. All ends when run() does.
template <class Self, class State>
class address_waits {
public:
  using address_type = typename State::address_type;
  address_waits(const address_waits&) = delete;
  address_waits& operator=(const address_waits&) = delete;

  // Until there is an address that may be used. `canceled` when `stop` is, or when run() has
  // ended. Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<address_type>> wait_for_address(io::cancel_token stop = {}) {
    const run_mark before = mark();
    while (true) {
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      const address_type address = self().now().address;
      if (!address.is_any())
        co_return address;
      if (ended_since(before))
        co_return std::unexpected(io::error::canceled);
      (void)co_await changed_.wait(stop);
    }
  }
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  auto wait_for_address(time::duration limit, io::cancel_token stop = {}) {
    return io::within(*loop_, limit, stop,
                      [this](io::cancel_token either) { return wait_for_address(either); });
  }

  // Until the state is another than `seen`, in any part, and gives it. `canceled` and what it
  // throws as above.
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
      (void)co_await changed_.wait(stop);
    }
  }

protected:
  // The first thing of an object to be made, so a config that is not valid touches nothing.
  // Throws: `invalid_argument` for one.
  template <class Config>
  address_waits(exec::executor& loop, const Config& config) : loop_(&loop), changed_(loop) {
    if (!config.valid())
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  }
  ~address_waits() = default;

  // Lives as long as a run() does, however it ends. Afterwards every wait ends.
  class running {
  public:
    explicit running(address_waits& self) noexcept : self_(&self) {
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
    address_waits* self_;
  };
  [[nodiscard]] bool is_running() const noexcept { return running_; }
  [[nodiscard]] exec::executor& loop() const noexcept { return *loop_; }
  // Pulsed (wake_all) whenever now() may have another answer.
  [[nodiscard]] sync::event& changed() noexcept { return changed_; }

private:
  struct run_mark {
    std::uint32_t ends;
    bool over; // a run() has ended, and none has begun since
  };
  [[nodiscard]] run_mark mark() const noexcept { return {ends_, ends_ != 0 && !running_}; }
  [[nodiscard]] bool ended_since(const run_mark& before) const noexcept {
    return before.over || ends_ != before.ends;
  }
  [[nodiscard]] const Self& self() const noexcept { return static_cast<const Self&>(*this); }

  exec::executor* loop_;
  sync::event changed_;    // never stays set
  std::uint32_t ends_ = 0; // how many run()s have ended
  bool running_ = false;
};

} // namespace vtr::net::detail
