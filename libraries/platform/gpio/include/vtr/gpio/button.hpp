// A push button, whose contacts bounce (decision 0243, item 8):
//
//   gpio::button button(pin, time);   // connects its pin to ground when pressed
//   while (co_await button.pressed())
//     ...                             // once for each press
//
// Contacts open and close many times within a few milliseconds. Here a press counts when
// the pin has been at rest for 20 ms, and once however long it lasts. So a press is reported
// 20 ms after its last bounce, and one that is shorter than that is not seen.
//
// `time` is a timer service, such as an exec::executor. The pin and `time` outlive the
// button, which switches the pin's edges on at the first `pressed()`, and off when it ends.
//
// pressed() is a coroutine: each call has a frame, until the press. The button itself
// allocates nothing.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/time/time.hpp>

namespace vtr::gpio {

// The level of the pin while the button is pressed.
enum class pressed_is : std::uint8_t { low, high };

// A button on a pin that has edges: `gpio::button button(pin, time)`.
template <edge_input Pin, io::timer_service Timers>
class button {
public:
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

  // Waits for the next press. **A press that came and went while nobody waited is lost**, so
  // a program that was busy does not get a row of old ones. A button that is still down
  // counts, if it was seen up before. One that is down at the first call counts after it was
  // let go.
  // Errors: `canceled` by `stop`; `unsupported` for a pin that has no edges; `busy` while
  // another task waits for the pin; `disarmed` when the pin is switched off meanwhile.
  [[nodiscard]] task<result<void>> pressed(io::cancel_token stop = {}) {
    if (!armed_) {
      if (const auto armed = pin_->arm(edge::both); !armed)
        co_return std::unexpected(armed.error());
      armed_ = true;
      was_down_ = down();
    }
    for (;;) {
      if (!moving_) {
        if (const auto moved = co_await pin_->wait_edge(stop); !moved)
          co_return std::unexpected(moved.error());
        moving_ = true;
      }
      for (;;) {
        const auto again = co_await io::within(
            *time_, rest, stop, [this](io::cancel_token over) { return pin_->wait_edge(over); });
        if (!again && again.error() == error::timed_out)
          break;
        if (!again)
          co_return std::unexpected(again.error()); // still moving, for the next call
      }
      moving_ = false;
      const bool is_down = down();
      if (!std::exchange(was_down_, is_down) && is_down)
        co_return result<void>{};
    }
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

} // namespace vtr::gpio
