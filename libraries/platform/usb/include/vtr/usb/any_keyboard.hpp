// The keyboard of a program that has nothing else on its USB, as one object (decision 0273):
//
//   static usb::any_keyboard keyboard(controller, time);
//   keyboard.start();
//   for (;;) {
//     const usb::key key = co_await keyboard.pressed();
//     if (key.ascii != 0)
//       line += key.ascii;
//   }
//
// It is every keyboard that is plugged in, in any socket, also behind hubs, now or later: they come
// and go, and pressed() goes on. The keys wait as in usb::keyboards (keyboards.hpp), which with
// usb::sockets is what a program takes that has sticks or a network socket beside its keyboard.
//
// Who wants whole lines, of a barcode scanner for example, takes usb::any_scanner
// (any_scanner.hpp).
//
// Memory: start() takes the coroutine frames that serve the sockets, and each keyboard and hub its
// own, from the frame allocator; and a buffer of 2 KB for each of them, and one or two more, from
// the page heap or a pool of the program's. The README has the sizes.
#pragma once

#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/detail/typed_alone.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb {

// The keyboards (above) on the controller `H`. start(), close(), count() and stats() are
// detail::typed_alone's.
template <watched_controller H, io::timer_service T, class Buffers = detail::not_its_own>
class any_keyboard : public detail::typed_alone<H, T, typed_keys, Buffers> {
  using alone = detail::typed_alone<H, T, typed_keys, Buffers>;

public:
  // It takes its buffers from the page heap. Both outlive the object, which is closed before it is
  // destroyed.
  any_keyboard(H& controller, T& timers) noexcept
    requires(Buffers::owned)
      : alone(controller, timers) {}
  // The same with the program's `buffers`, which outlive it too: of 2 KB, which every device's
  // descriptors fit.
  template <class Pool>
  any_keyboard(H& controller, T& timers, Pool& buffers) noexcept
      : alone(controller, timers, buffers) {}

  // The next key that is pressed, the oldest first. One task at a time: a second one panics. Two
  // coroutine frames while it waits.
  // Throws: `state_conflict` (closed) before start(), after close(), and when the controller has
  // stopped, once the keys that wait are taken; `out_of_space` for a refused frame.
  task<key> pressed() { return this->template next<key>(take{}, {}); }
  // The same until `stop`, and then an empty optional.
  task<std::optional<key>> pressed(io::cancel_token stop) {
    return this->template next<std::optional<key>>(take{}, stop);
  }

private:
  struct take {
    std::optional<key> operator()(typed_keys& typed) const noexcept {
      if (typed.empty())
        return std::nullopt;
      const std::optional<key> oldest = typed.oldest();
      typed.pop();
      return oldest;
    }
  };
};

// `usb::any_keyboard keyboard(controller, time);`
template <class H, class T>
any_keyboard(H&, T&) -> any_keyboard<H, T, detail::its_own_buffers>;
template <class H, class T, class Pool>
any_keyboard(H&, T&, Pool&) -> any_keyboard<H, T>;

} // namespace vtr::usb
