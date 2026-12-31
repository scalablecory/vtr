// What the two boards have in common (board.hpp, testing/board.hpp): the adapter of a machine, the
// machine's time on the bus, from the board's constructor to its destructor, and the two loops.
//
// The bus and the drivers have the machine's own loop, the network and its program another: so
// net::run can tell a sleeping coroutine of the program's from the driver's timers, and what a
// board does at an end, when the network may be gone, resumes nothing that slept on its loop.
#pragma once

#include <cstddef>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv_board/detail/adapter_news.hpp>
#include <vtr/hyperv_board/detail/power_button.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::detail {

// How long an adapter that ends waits for frames that are being sent, and the next network for one
// that is being started or stopped. The host takes a frame within a millisecond when it works.
inline constexpr time::duration host_answers_within = time::seconds(1);

// `Events` is the board without its loops: the machine's events and what else goes on beside it.
// `Kept` is the adapter: a kept_adapter, or a kept_lanes (lanes_on_bus.hpp).
template <class Kept>
class time_on_bus {
public:
  // `vm` outlives this.
  explicit time_on_bus(guest& vm, adapter_options options) noexcept
      : vm_(&vm), last_(vm), card(vm, options), program_loop_(time::clock_ref(vm.loop())) {}
  time_on_bus(const time_on_bus&) = delete;
  time_on_bus& operator=(const time_on_bus&) = delete;
  // After leave(). Panics when a coroutine still waits for the machine: one that the program left
  // behind when it ended. Who was told to end a moment ago does so here.
  ~time_on_bus() {
    (void)vm_->loop().run_ready(exec::loop_config{}.ready_budget);
    if (button_ != nullptr)
      button_->end();
  }

  // Runs the bus's loop until the machine is on the bus, and stays there. Throws: as guest::run.
  template <io::blocking_event_source Events>
  void join(Events& events) {
    if (under_way_)
      return;
    joined_ = served_ = false;
    end_.emplace();
    ended_.of = this;
    ended_.on_done = [](detached_hook* hook) noexcept {
      static_cast<ended*>(hook)->of->under_way_ = false;
    };
    // Either may be refused its memory, and then nothing is under way.
    if (!start_detached(stay_and_tell(), &ended_, "a board's time on the bus"))
      raise<out_of_space>(errc::no_space);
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

  // Before a network has the card. A machine whose adapter owes nothing to the host, nor the host
  // to it, stays on the bus; what the host left unanswered only a leave ends. Throws: as join().
  // Panics when the last network is still there.
  template <io::blocking_event_source Events>
  void begin_network(Events& events) {
    if (has_network_)
      panic("hv::board: a net::machine is made on it while the last one lives: a board has one "
            "network at a time");
    using enum kept_standing;
    // At its first network an adapter is often being started, and the host has had no time.
    if (under_way_ && served_ && card.stands() == under_way)
      wait_for([this] { return card.stands() != under_way; }, events);
    if (under_way_ && (card.stands() == in_vain || (served_ && card.stands() == under_way)))
      leave(events);
    join(events);
    has_network_ = served_ = true;
  }

  // What the end of a network_adapter does. The board may join again afterwards.
  template <io::blocking_event_source Events>
  void let_go(Events& events, const buffer_pool& frames) noexcept {
    has_network_ = false;
    const auto back = [&] { return frames.in_use() == 0; };
    if (back())
      return;
    wait_for(back, events);
    if (!back()) {
      vm_->needs_memory_back();
      leave(events);
    }
    if (!back())
      panic("hv::board: the network ends while the host still has frames of it to send, and it "
            "did not let go of them when the machine left");
  }

  // The board's off(). The first call begins to listen for the host's wish, in this time on the bus
  // and in each one after it. Throws: `out_of_space`, and may be called again.
  io::cancel_token off() {
    if (button_ == nullptr)
      button_ = power_button::make(*vm_);
    if (button_ == nullptr)
      raise<out_of_space>(errc::no_space);
    auto& button = static_cast<power_button&>(*button_);
    if (under_way_)
      button.listen(end_->token());
    return button.pressed();
  }
  // What is new about the adapter, for the person at the machine: a line, or an empty one.
  [[nodiscard]] std::string_view news() noexcept { return news_.look(card); }

  // The loop of the network and its program, which turns the bus's with each of its polls.
  [[nodiscard]] exec::executor& program_loop() noexcept { return program_loop_; }
  template <io::blocking_event_source Events>
  bool poll(Events& events) noexcept {
    exec::executor& loop = vm_->loop();
    bool any = loop.fire_timers() != 0;
    any |= loop.run_ready(exec::loop_config{}.ready_budget) != 0;
    any |= events.poll();
    // What the adapter's poll has woken is ready by now: a processor that slept without this look
    // would have its start or its end wait for the next interrupt.
    return any || loop.has_ready();
  }
  template <io::blocking_event_source Events>
  void wait(Events& events, time::instant deadline) noexcept {
    const time::instant own = vm_->loop().next_timer();
    events.wait(own < deadline ? own : deadline);
  }

protected:
  [[nodiscard]] guest& vm() noexcept { return *vm_; }
  // Until `done()`, or for as long as a host that works takes.
  template <class Done, io::blocking_event_source Events>
  void wait_for(Done done, Events& events) noexcept {
    exec::executor& loop = vm_->loop();
    io::cancel_source late;
    const exec::executor::deadline limit(loop, late, loop.now() + host_answers_within);
    exec::event_loop(loop, [&] { return done() || late.requested(); }, events);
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
    under_way_ = true;
    try {
      co_await vm_->on_bus(stay());
    } catch (...) {
      failure_ = std::current_exception();
    }
  }

  // Looks when the card is gone, which has a timer and a channel until then where the host left it
  // unanswered.
  struct nobody_waits {
    guest* vm;
    explicit nobody_waits(guest& machine) noexcept : vm(&machine) {}
    nobody_waits(const nobody_waits&) = delete;
    nobody_waits& operator=(const nobody_waits&) = delete;
    ~nobody_waits() {
      const exec::executor& loop = vm->loop();
      if (loop.armed_timers() != 0 || loop.has_ready() || vm->bus().waited_for())
        panic("hv::board: it ends while a coroutine still waits for the machine, for its clock, a "
              "disk or shutdown_requested: end that wait with the program, by exec::when_any or "
              "the token of exec::with_scope");
    }
  };

  guest* vm_;
  nobody_waits last_;

public:
  Kept card;

private:
  exec::executor program_loop_;
  std::optional<io::cancel_source> end_; // of stay(): made by each join()
  ended ended_;
  std::exception_ptr failure_;
  board_part* button_ = nullptr; // a power_button, from the first off() to the board's end
  adapter_news news_;
  bool under_way_ = false; // from join()'s start to the end of the leave
  bool joined_ = false;
  bool served_ = false;      // a network has had the card since the last join()
  bool has_network_ = false; // one has it now
};

} // namespace vtr::hyperv::detail
