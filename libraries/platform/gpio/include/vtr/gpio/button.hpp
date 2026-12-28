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
// The rest is counted from when the program saw the pin move, for no edge says when it came. A
// program that holds the core reports a press later by as much, and misses one that is over
// before the pin's driver is polled again.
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
  // One that still lasts counts, if a wait has seen the button up since the last press: without
  // it nobody can tell a second press from the contacts of the first one. A button that is
  // down at the first call counts after it was let go.
  // Errors: `canceled` by `stop`; `busy` while another task waits for the pin; `disarmed` when
  // the pin was switched off meanwhile, and the next call switches it on again; `unsupported`
  // for a pin that has no edges; what else the pin's driver reports, such as `fault`. The
  // button can be used after each of them. A loop that asks again pauses first.
  [[nodiscard]] settled pressed(io::cancel_token stop = {}) noexcept { return {*this, true, stop}; }
  // Waits until the button is up, and returns at once when it is up already and at rest. The
  // errors are those of pressed().
  [[nodiscard]] settled released(io::cancel_token stop = {}) noexcept {
    return {*this, false, stop};
  }

private:
  bool down() noexcept { return pin_->read() == (level_ == pressed_is::high); }
  // The driver has seen an edge: the rest begins anew.
  void moved() noexcept {
    moving_ = true;
    seen_down_ = down();
  }
  // No edge came for `rest`, so the pin has the level that it had after the last one. The pin
  // is not read: one that has just moved again would be taken for a rest at its new level.
  void rested() noexcept {
    moving_ = false;
    fresh_ = seen_down_ && (fresh_ || !was_down_);
    was_down_ = seen_down_;
  }
  // Whether a wait for a press, or for the button to be up, is over. The level now has to
  // agree with the last rest: if not, an edge is on its way.
  bool is(bool want_down) noexcept {
    return !moving_ && was_down_ == want_down && down() == want_down && (!want_down || fresh_);
  }

  Pin* pin_;
  Timers* time_;
  pressed_is level_;
  bool armed_ = false;
  bool moving_ = false;    // an edge came, and the rest after it did not yet
  bool seen_down_ = false; // at the last edge, while moving_
  bool was_down_ = false;  // when the pin was last at rest
  bool fresh_ = false;     // was_down_, and no pressed() has given that press yet
};

// What pressed() and released() return: awaited where it is made. It is one wait for an edge
// after the other. While the pin moves each has a deadline, and one that meets it was the rest.
template <edge_input Pin, io::timer_service Timers>
class button<Pin, Timers>::settled : edge_callback, io::cancel_registration {
public:
  settled(button& of, bool want_down, io::cancel_token stop) noexcept
      : edge_callback{&edge_ended}, button_(&of), stop_(stop), want_down_(want_down) {}
  settled(const settled&) = delete;
  settled& operator=(const settled&) = delete;

  bool await_ready() noexcept {
    button& of = *button_;
    if (!of.armed_) {
      if (const auto armed = of.pin_->arm(edge::both); !armed)
        return failed(armed.error());
      of.armed_ = true;
      of.moving_ = of.fresh_ = false;
      of.was_down_ = of.down();
    }
    if (stop_.requested())
      return failed(error::canceled);
    return over(false);
  }
  void await_suspend(std::coroutine_handle<> waiter) noexcept {
    waiter_ = waiter;
    stop_.register_callback(*this, &on_stop);
    wait();
  }
  result<void> await_resume() noexcept { return result_; }

private:
  // Makes an edge_awaiter, which cannot be moved, where the optional keeps it.
  struct edge_of {
    Pin& pin;
    io::cancel_token stop;
    operator edge_awaiter() noexcept { return pin.wait_edge(stop); } // NOLINT(*-explicit-*)
  };

  // Whether the wait is over. If not, edge_ is ready to be waited with. The edges that came
  // before are looked at first: `at_rest`, that the deadline has passed, is true only if there
  // are none.
  bool over(bool at_rest) noexcept {
    button& of = *button_;
    while (edge_.emplace(edge_of{*of.pin_, end_.token()}).await_ready()) {
      if (const auto edge = edge_->await_resume(); !edge)
        return failed(edge.error());
      of.moved();
      at_rest = false;
    }
    if (at_rest)
      of.rested();
    if (!of.is(want_down_))
      return false;
    if (want_down_)
      of.fresh_ = false;
    edge_.reset();
    return true;
  }
  void wait() noexcept {
    edge_->await_call(*this);
    if (button_->moving_)
      rest_.emplace(*button_->time_, end_, button_->time_->now() + rest);
  }
  // Called from the driver's poll(). Resumes the task last, which may destroy this.
  static void edge_ended(edge_callback* self) noexcept {
    auto* me = static_cast<settled*>(self);
    me->rest_.reset();
    const auto edge = me->edge_->await_resume();
    const bool at_rest = !edge && edge.error() == error::canceled && !me->stopped_;
    if (edge)
      me->button_->moved();
    if (at_rest)
      me->end_.reset(); // the deadline's request
    if (edge || at_rest ? me->over(at_rest) : me->failed(edge.error()))
      me->waiter_.resume();
    else
      me->wait();
  }
  bool failed(error why) noexcept {
    edge_.reset();
    if (why == error::not_armed) // switched off while nobody waited
      why = error::disarmed;
    if (why == error::disarmed)
      button_->armed_ = false;
    result_ = std::unexpected(why);
    return true;
  }
  static void on_stop(io::cancel_registration* self) noexcept {
    auto* me = static_cast<settled*>(self);
    me->stopped_ = true;
    me->end_.request_cancel();
  }

  button* button_;
  io::cancel_token stop_; // the program's
  io::cancel_source end_; // ends an edge wait: by stop_, or because the pin is at rest
  std::coroutine_handle<> waiter_{};
  std::optional<edge_awaiter> edge_;              // while it waits
  std::optional<typename Timers::deadline> rest_; // while the pin has moved and is not at rest
  result<void> result_{};
  bool want_down_;
  bool stopped_ = false; // stop_ was requested during the wait
};

} // namespace vtr::gpio
