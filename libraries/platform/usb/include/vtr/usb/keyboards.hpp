// Every keyboard that is plugged in, in any socket, as one (decision 0246):
//
//   usb::keyboards keys(controller, time, buffers);
//   usb::sockets usb(controller, time, buffers, keys);
//   while (const auto key = co_await keys.pressed(stop))
//     if (key->ascii != 0)
//       line += key->ascii;
//
// with usb.run() beside it. It is a taker for usb::sockets that takes each keyboard with the boot
// protocol (hid_keyboard.hpp), and a mouse or the like in the same device with it. Keyboards come
// and go; pressed() goes on.
//
// The keys wait in one queue in the order in which they were pressed, `room` of them, 4.5 KB in the
// object: a program may be busy for half a minute with somebody typing. When it is full the
// newest key is dropped, and counted in stats().
//
// Each keyboard has a task, whose frame comes from the frame allocator, and one of `buffers` while
// it is plugged in: 64 bytes or more, for the controller to write in. One that cannot have them,
// or that refuses a request, is tried again once a second until it is pulled out.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/socket.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb {

// A key that was pressed. Shift and its like are keys too, whose `ascii` is 0.
struct key {
  std::uint8_t usage = 0;     // which, by the HID Usage Tables' chapter 10
  std::uint8_t modifiers = 0; // the bits of the boot report: control, shift, alt and so on
  char ascii = 0;             // what it types on a US layout, 0 for nothing
  socket at{};                // the keyboard's
};

// What `keyboards` counts.
struct keyboards_stats {
  std::uint64_t keys = 0;    // that were pressed
  std::uint64_t dropped = 0; // of them, those that found the queue full
  std::uint64_t retries = 0; // starts of a keyboard that failed, or had no memory
};

// What `keyboards` makes of the keys: here a queue of them. any_scanner.hpp's typed_lines makes
// lines.
class typed_keys {
public:
  // How many keys wait: a fast typist makes 15 a second.
  static constexpr std::size_t room = 512;
  // What it keeps of each keyboard, in that one's task.
  struct part {};

  [[nodiscard]] std::size_t waiting() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  // The oldest key, and takes it away. Only when there is one.
  [[nodiscard]] const key& oldest() const noexcept { return queue_[first_]; }
  void pop() noexcept {
    first_ = (first_ + 1) % room;
    --count_;
  }
  // Takes what `from` has, after each of its reads.
  template <class Keyboard, class T>
  void take(part&, socket at, Keyboard& from, T& timers) noexcept;

  keyboards_stats stats{};

private:
  std::array<key, room> queue_{};
  std::size_t first_ = 0, count_ = 0;
};

// The keyboards (above) on the controller `H`.
template <host_controller H, io::timer_service T, class Typed = typed_keys>
class keyboards {
public:
  // How many keys wait.
  static constexpr std::size_t room = Typed::room;
  // How long after a start that failed the next one comes.
  static constexpr time::duration retry_period = time::seconds(1);

  // All of them outlive the object, which outlives the usb::sockets that it is given to.
  template <class Pool>
  keyboards(H& controller, T& timers, Pool& buffers) noexcept
      : controller_(&controller), timers_(&timers), buffers_(buffers) {
    tasks_.on_done = [](detached_hook* self) noexcept { --static_cast<tasks*>(self)->running; };
  }
  keyboards(const keyboards&) = delete;
  keyboards& operator=(const keyboards&) = delete;
  // After close(), or once every keyboard was told as gone.
  ~keyboards() { VTR_ASSERT(tasks_.running == 0 && waiter_ == nullptr); }

  // The next key of any keyboard, the oldest first. canceled after `stop`; the keys that wait stay.
  // no_buffer_space at once while another pressed() waits. One coroutine frame while it runs.
  // Throws: nothing of its own; `out_of_space` for a refused frame.
  task<io::result<key>> pressed(io::cancel_token stop = {});

  // How many keys wait.
  [[nodiscard]] std::size_t waiting() const noexcept { return typed_.waiting(); }
  // How many keyboards are plugged in.
  [[nodiscard]] std::uint32_t count() const noexcept { return tasks_.running; }
  [[nodiscard]] const auto& stats() const noexcept { return typed_.stats; }

  // --- for any_keyboard and any_scanner, which wait themselves ---
  // What was typed.
  [[nodiscard]] Typed& typed() noexcept { return typed_; }
  // While it lives, wake(), which the next key calls, cancels `woken`. One at a time.
  class waiting_now {
  public:
    waiting_now(keyboards& keys, io::linked_cancel_source& woken) noexcept : at_(&keys.waiter_) {
      *at_ = &woken;
    }
    waiting_now(const waiting_now&) = delete;
    waiting_now& operator=(const waiting_now&) = delete;
    ~waiting_now() { *at_ = nullptr; }

  private:
    io::linked_cancel_source** at_;
  };
  [[nodiscard]] bool awaited() const noexcept { return waiter_ != nullptr; }
  void wake() noexcept {
    if (waiter_ != nullptr)
      waiter_->source().request_cancel();
  }

  // Ends the reading of every keyboard, before the object is destroyed while they are plugged in.
  // After the usb::sockets that it is given to has ended.
  task<void> close();

  // --- a taker of usb::sockets ---
  bool connected(socket at, const device& found, std::span<const std::byte> configuration);
  task<void> disconnected(socket at);
  // A keyboard that found no memory is to be offered again.
  usb::wish wish() noexcept {
    return std::exchange(refused_, false) ? usb::wish::offers : usb::wish::none;
  }

private:
  // A keyboard, in its task's frame.
  struct node : list_hook {
    node(keyboards& of, socket where, const device& found) noexcept
        : all(&of), at(where), dev(found), keys(*of.controller_, *of.timers_) {
      of.nodes_.push_back(*this);
    }
    node(const node&) = delete;
    node& operator=(const node&) = delete;
    ~node() {
      if constexpr (requires { all->typed_.gone(part); }) {
        all->typed_.gone(part);
        all->wake();
      }
      intrusive_list<node>::erase(*this);
    }

    keyboards* all;
    socket at;
    device dev;
    io::cancel_source stop;
    hid::keyboard<H, T, 16> keys; // a report makes no more than 14 events
    [[no_unique_address]] typename Typed::part part{};
  };
  struct tasks : detached_hook {
    std::uint32_t running = 0;
  };

  // Serves a keyboard until it is told to stop, or the controller has stopped.
  task<void> serve(socket at, device found, hid::keyboard_function function);
  // Starts it. False when that failed. Not in `serve`'s frame, which is there all the time.
  [[gnu::noinline]] task<bool> begin(node& one, const hid::keyboard_function& function);
  void collect(node& from) noexcept;
  [[nodiscard]] node* find(socket at) noexcept;

  H* controller_;
  T* timers_;
  buffer_source buffers_;
  intrusive_list<node> nodes_;
  tasks tasks_;
  bool refused_ = false;                       // a keyboard was not taken, for want of memory
  io::linked_cancel_source* waiter_ = nullptr; // what wakes pressed(), while it waits
  Typed typed_{};
};

// `usb::keyboards keys(controller, time, buffers);`
template <class H, class T, class Pool>
keyboards(H&, T&, Pool&) -> keyboards<H, T>;

} // namespace vtr::usb

#include <vtr/usb/detail/keyboards_impl.hpp> // IWYU pragma: export
