// What any_keyboard.hpp and any_scanner.hpp share: a usb::keyboards with a usb::sockets of its own,
// which runs from start() to close(), and the wait for what was typed.
#pragma once

#include <cstdint>
#include <exception>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb::detail {

// `Typed` is what becomes of the keys: keyboards.hpp's typed_keys, or any_scanner.hpp's lines.
template <watched_controller H, io::timer_service T, class Typed>
class typed_alone {
public:
  typed_alone(const typed_alone&) = delete;
  typed_alone& operator=(const typed_alone&) = delete;

  // Meets every keyboard that is plugged in, and from now on whoever comes. Nothing if it runs. The
  // controller has been started, and nobody else serves its sockets.
  // Throws: `out_of_space` (no_buffer_space) without a buffer or a coroutine frame to begin with;
  // it may be called again.
  void start() {
    if (serving_.running)
      return;
    stop_.reset();
    auto all = serve();
    serving_.running = true;
    if (!start_detached(std::move(all), &serving_, "usb keyboards")) {
      serving_.running = false;
      vtr::raise<vtr::out_of_space>(io::error::no_buffer_space);
    }
    if (serving_.failure)
      std::rethrow_exception(std::exchange(serving_.failure, nullptr));
  }

  // Ends all of it, before the object is destroyed. What was typed and not taken stays. A task that
  // waits meanwhile gets `closed`. start() begins anew.
  task<void> close() {
    stop_.request_cancel();
    while (serving_.running)
      co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
    auto rest = keys_.close();
    co_await std::move(rest);
  }

  // How many keyboards are plugged in.
  [[nodiscard]] std::uint32_t count() const noexcept { return keys_.count(); }
  // What was typed, and what of it was dropped.
  [[nodiscard]] const auto& stats() const noexcept { return keys_.stats(); }

protected:
  template <class Pool>
  typed_alone(H& controller, T& timers, Pool& buffers) noexcept
      : controller_(&controller), timers_(&timers), buffers_(buffers),
        keys_(controller, timers, buffers_) {
    serving_.keys = &keys_;
    serving_.on_done = [](detached_hook* self) noexcept {
      auto& ended = *static_cast<serving*>(self);
      ended.running = false;
      ended.keys->wake(); // nothing comes any more
    };
    serving_.on_failure = [](detached_hook* self, std::exception_ptr why) noexcept {
      static_cast<serving*>(self)->failure = std::move(why); // NOLINT(performance-move-const-arg)
    };
  }
  ~typed_alone() { VTR_ASSERT(!serving_.running); } // close() comes first

  [[nodiscard]] Typed& typed() noexcept { return keys_.typed(); }

  // The first `Answer` that `take(typed)` has, as an optional; an empty one after `stop`.
  template <class Answer, class Take>
  task<Answer> next(Take take, io::cancel_token stop) {
    if (keys_.awaited())
      vtr::panic("usb: two tasks wait for the same keyboards");
    for (;;) {
      if (const auto got = take(keys_.typed()))
        co_return Answer(*got);
      if (stop.requested())
        co_return Answer{};
      if (!serving_.running)
        raise_ended();
      io::linked_cancel_source woken(stop);
      const typename keyboards<H, T, Typed>::waiting_now now(keys_, woken);
      // The hour is no limit: the loop goes on.
      co_await io::pause_until(*timers_, timers_->now() + time::seconds(3600), woken.token());
    }
  }

private:
  // The task that serves the sockets.
  struct serving : detached_hook {
    keyboards<H, T, Typed>* keys = nullptr;
    bool running = false;
    std::exception_ptr failure{}; // why it ended, until somebody is told
  };

  task<void> serve() {
    sockets<H, T, keyboards<H, T, Typed>> all(*controller_, *timers_, buffers_, keys_);
    auto run = all.run(stop_.token());
    co_await std::move(run);
  }
  [[noreturn, gnu::cold, gnu::noinline]] void raise_ended() {
    if (serving_.failure)
      std::rethrow_exception(std::exchange(serving_.failure, nullptr));
    vtr::raise<vtr::state_conflict>(vtr::errc::closed);
  }

  H* controller_;
  T* timers_;
  buffer_source buffers_;
  keyboards<H, T, Typed> keys_;
  io::cancel_source stop_;
  serving serving_{};
};

} // namespace vtr::usb::detail
