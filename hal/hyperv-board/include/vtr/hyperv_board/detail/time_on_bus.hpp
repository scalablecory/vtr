// What the two boards have in common (board.hpp, testing/board.hpp): the adapter of a machine, and
// the machine's time on the bus, from the board's constructor to its destructor.
#pragma once

#include <exception>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv_board/network_adapter.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::detail {

// How long an adapter that ends waits for frames that are being sent. The host takes them within a
// millisecond when it works.
inline constexpr time::duration frames_back_within = time::seconds(1);

// `Events` is the board: the machine's events and what else goes on beside it.
class time_on_bus {
public:
  // `vm` outlives this.
  explicit time_on_bus(guest& vm, adapter_options options) noexcept : vm_(&vm), card(vm, options) {}
  time_on_bus(const time_on_bus&) = delete;
  time_on_bus& operator=(const time_on_bus&) = delete;

  // Runs the loop until the machine is on the bus, and stays there. It leaves first when the host
  // keeps the memory of the adapter, which only the leave gives back. Throws: as guest::run.
  template <io::blocking_event_source Events>
  void join(Events& events) {
    if (!card.ready())
      leave(events);
    if (under_way_)
      return;
    joined_ = false;
    end_.emplace();
    ended_.of = this;
    ended_.on_done = [](detached_hook* hook) noexcept {
      static_cast<ended*>(hook)->of->under_way_ = false;
    };
    under_way_ = true;
    if (!start_detached(stay_and_tell(), &ended_, "a board's time on the bus")) {
      under_way_ = false;
      raise<out_of_space>(errc::no_space);
    }
    exec::event_loop(vm_->loop(), [this] { return joined_ || !under_way_; }, events);
    if (!under_way_)
      std::rethrow_exception(std::exchange(failure_, nullptr));
  }

  // Runs it until the devices have stopped and the bus is left, within run's bounds.
  template <io::blocking_event_source Events>
  void leave(Events& events) noexcept {
    if (!under_way_)
      return;
    end_->request_cancel();
    exec::event_loop(vm_->loop(), [this] { return !under_way_; }, events);
  }

  // What the end of a network_adapter does. The board may join again afterwards.
  template <io::blocking_event_source Events>
  void let_go(Events& events, const buffer_pool& frames) noexcept {
    const auto back = [&] { return frames.in_use() == 0; };
    if (back())
      return;
    {
      io::cancel_source late;
      const exec::executor::deadline limit(vm_->loop(), late,
                                           vm_->loop().now() + frames_back_within);
      exec::event_loop(vm_->loop(), [&] { return back() || late.requested(); }, events);
    }
    if (!back())
      leave(events);
    if (!back())
      panic("hv::board: the network ends while the host still has frames of it to send, and it "
            "did not let go of them when the machine left");
  }

private:
  struct ended : detached_hook {
    time_on_bus* of = nullptr;
  };
  task<void> stay() {
    joined_ = true;
    (void)co_await vm_->loop().sleep_until(time::instant::max(), end_->token());
  }
  // A conversion boundary (decision 0096 item 17): join() throws what kept it from joining.
  task<void> stay_and_tell() {
    try {
      co_await vm_->on_bus(stay());
    } catch (...) {
      failure_ = std::current_exception();
    }
  }

  guest* vm_;

public:
  kept_adapter card;

private:
  std::optional<io::cancel_source> end_; // of stay(): made by each join()
  ended ended_;
  std::exception_ptr failure_;
  bool under_way_ = false; // from join()'s start to the end of the leave
  bool joined_ = false;
};

} // namespace vtr::hyperv::detail
