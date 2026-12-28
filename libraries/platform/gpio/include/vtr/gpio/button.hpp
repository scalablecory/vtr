// A push button, whose contacts bounce (decisions 0243, item 8, and 0274):
//
//   gpio::button button(pin, time);   // connects its pin to ground when pressed
//   while (co_await button.pressed()) // once for each press
//     ...
//   // A long press: not let go within 800 ms, `timed_out`.
//   const auto brief = co_await io::within(time, time::milliseconds(800),
//                                          [&](auto stop) { return button.released(stop); });
//
// Contacts open and close many times within a few milliseconds. Here the button is down, or
// up, when the pin has been at rest for 20 ms. So a press is reported 20 ms after its last
// bounce, once however long it lasts, and one that is shorter than that is not seen.
//
// `time` is a timer service, such as an exec::executor. The pin and `time` outlive the
// button, and the button every wait for it. It switches the pin's edges on at the first wait,
// and off when it ends.
//
// Nothing is allocated, and there is no coroutine here: a wait lies in the frame of the task
// that awaits it, and lets go of the pin, the timer and `stop` when it is destroyed. A task is
// resumed from the poll() of the pin's driver, as after wait_edge.
#pragma once

#include <coroutine>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::gpio {

// The level of the pin while the button is pressed.
enum class pressed_is : std::uint8_t { low, high };

// A button on a pin that has edges: `gpio::button button(pin, time)`.
template <edge_input Pin, io::timer_service Timers>
class button {
public:
  class settled;

  // How long the pin has to be at rest.
  static constexpr time::duration rest = time::milliseconds(20);

  button(Pin& pin, Timers& time, pressed_is level = pressed_is::low) noexcept
      : pin_(&pin), time_(&time), level_(level) {}
  button(const button&) = delete;
  button& operator=(const button&) = delete;
  ~button() {
    if (armed_)
      pin_->disarm();
  }

  // Waits for the next press: `co_await` gives a result<void>. **A press that came and went
  // while nobody waited is lost**, so a program that was busy does not get a row of old ones.
  // A button that is still down counts, if it was seen up before. One that is down at the
  // first call counts after it was let go.
  // Errors: `canceled` by `stop`; `unsupported` for a pin that has no edges; `busy` while
  // another task waits for the pin; `disarmed` when the pin is switched off meanwhile.
  [[nodiscard]] settled pressed(io::cancel_token stop = {}) noexcept { return {*this, true, stop}; }
  // Waits until the button is up, and returns at once when it is up already. The errors are
  // those of pressed().
  [[nodiscard]] settled released(io::cancel_token stop = {}) noexcept {
    return {*this, false, stop};
  }

private:
  bool down() noexcept { return pin_->read() == (level_ == pressed_is::high); }

  Pin* pin_;
  Timers* time_;
  pressed_is level_;
  bool armed_ = false;
  bool was_down_ = false; // when the pin was last at rest
  bool moving_ = false;   // an edge came, and the rest after it did not yet
};

// What pressed() and released() return: awaited where it is made. It is one wait for an edge
// after the other. While the pin moves each has a deadline, and one that meets it was the rest.
template <edge_input Pin, io::timer_service Timers>
class button<Pin, Timers>::settled : edge_callback {
public:
  settled(button& of, bool want_down, io::cancel_token stop) noexcept
      : edge_callback{&edge_ended}, button_(&of), stop_(stop), end_(stop), want_down_(want_down) {}
  settled(const settled&) = delete;
  settled& operator=(const settled&) = delete;

  bool await_ready() noexcept {
    button& of = *button_;
    if (!of.armed_) {
      result_ = of.pin_->arm(edge::both);
      if (!result_)
        return true;
      of.armed_ = true;
      of.was_down_ = of.down();
    }
    // The pin is looked at too: it may have moved while nobody waited.
    return !want_down_ && !of.moving_ && !of.was_down_ && !of.down();
  }
  bool await_suspend(std::coroutine_handle<> waiter) noexcept {
    waiter_ = waiter;
    return wait();
  }
  result<void> await_resume() noexcept { return result_; }

private:
  // Makes an edge_awaiter, which cannot be moved, where the optional keeps it.
  struct edge_of {
    Pin& pin;
    io::cancel_token stop;
    operator edge_awaiter() noexcept { return pin.wait_edge(stop); } // NOLINT(*-explicit-*)
  };

  // Waits for the next edge. False when there is nothing more to wait for.
  bool wait() noexcept {
    for (;;) {
      edge_.emplace(edge_of{*button_->pin_, end_.token()});
      if (!edge_->await_ready()) {
        edge_->await_call(*this);
        if (button_->moving_)
          rest_.emplace(*button_->time_, end_.source(), button_->time_->now() + rest);
        return true;
      }
      if (over()) // an edge that came before the wait, or an error
        return false;
    }
  }
  static void edge_ended(edge_callback* self) noexcept {
    auto* me = static_cast<settled*>(self);
    me->rest_.reset();
    if (me->over() || !me->wait())
      me->waiter_.resume();
  }
  // What the end of an edge wait means: whether the whole wait is over with it.
  bool over() noexcept {
    const auto edge = edge_->await_resume();
    button& of = *button_;
    if (edge) {
      of.moving_ = true;
      return false;
    }
    edge_.reset();
    if (edge.error() != error::canceled || stop_.requested()) {
      result_ = std::unexpected(edge.error());
      return true;
    }
    end_.source().reset(); // the deadline's: the pin is at rest
    of.moving_ = false;
    const bool was_down = std::exchange(of.was_down_, of.down());
    return want_down_ ? of.was_down_ && !was_down : !of.was_down_;
  }

  button* button_;
  io::cancel_token stop_;        // the program's
  io::linked_cancel_source end_; // ends an edge wait: by stop_, or because the pin is at rest
  std::coroutine_handle<> waiter_{};
  std::optional<edge_awaiter> edge_;              // while it waits
  std::optional<typename Timers::deadline> rest_; // while the pin has moved and is not at rest
  result<void> result_{};
  bool want_down_;
};

} // namespace vtr::gpio
