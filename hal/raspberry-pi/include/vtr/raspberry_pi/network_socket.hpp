// The network socket of a Raspberry Pi 3B as one object (decision 0246): an io::packet_device that
// starts its chip by itself, and again whenever that is needed.
//
//   static pi::usb_port usb(board);
//   static pi::network_socket network(usb, board, time, buffers);
//   static usb::keyboards keys(usb, time, buffers);
//   static usb::sockets sockets(usb, time, buffers, network, keys);
//   usb.start();
//   network.start();                              // asks the firmware for the Pi's own address
//   co_await sockets.run(stop);                   // which runs the network socket as well
//
// Behind the socket is a USB device, the LAN9514's Ethernet (vtr/lan95xx), on the hub that the
// Pi's other sockets are on: so this is a taker for usb::sockets, and keyboards and sticks are
// others beside it. A USB adapter that speaks CDC-ECM takes its place with one word more, for a
// board without a network socket, and for QEMU's Pi, whose adapter it is:
//
//   static pi::network_socket network(usb, board, time, buffers, pi::ecm_adapter{});
//
// run() starts the chip when it comes. A start that fails is tried again after retry_period, and
// after failures_before_reset of them in a row the chip's socket on the hub is reset, which the
// other sockets do not notice. A chip that was lost in the middle, or that was left inside a frame,
// is started again as well. Meanwhile receive() and try_transmit() throw, and a receive that waits
// ends so: a receive loop waits a little and tries again.
//
// One chip at a time, the first that comes. An ecm_adapter that turns out to have no such function,
// or another address than the one before it (the network stack has that one), is left alone until
// it is pulled out, and the next one is taken.
//
// Memory: run() holds six small coroutine frames, and more during a start (the README has the
// sizes); the driver keeps one of `buffers` while the chip runs, and a start takes one more: of
// 2048 bytes. Sending and receiving allocate nothing. The object has static storage, as the
// controller writes into it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/lan95xx/lan95xx.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/recovery.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/socket.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::raspberry_pi {

// What is behind the socket: which devices it is, and their driver. A program names one of the two.
// The chip on a 3B's board. It has no address of its own: start() asks the firmware.
struct own_chip {
  template <class H, class T>
  using driver = lan95xx::device<H, T>;
  using finder = lan95xx::function_finder;
  static constexpr bool others_look_like_it = false; // to takes()
  static bool takes(const usb::device& found, std::span<const std::byte>) noexcept {
    return lan95xx::is_lan95xx(found.descriptor);
  }
};
// A USB network adapter with CDC-ECM, in any of its configurations. It has an address of its own.
struct ecm_adapter {
  template <class H, class T>
  using driver = usb::cdc::ecm_device<H, T>;
  using finder = usb::cdc::ecm_finder;
  static constexpr bool others_look_like_it = true;
  static bool takes(const usb::device& found, std::span<const std::byte> first) noexcept {
    return usb::cdc::find_ecm(first).has_value() ||
           (found.descriptor.device_class == usb::cdc::class_communications &&
            found.descriptor.configurations > 1);
  }
};

// What a network_socket has done.
struct network_socket_stats {
  std::uint32_t starts = 0;   // that succeeded
  std::uint32_t failures = 0; // starts that failed
  std::uint32_t resets = 0;   // of the chip's socket, wished for
  std::uint32_t refused = 0;  // adapters that were left alone
};

// The socket (above). `Port` is the pi::usb_port, `Board` the pi::board.
template <class Port, class Board, io::timer_service T, class Adapter = own_chip>
class network_socket {
public:
  using driver_type = typename Adapter::template driver<Port, T>;
  static constexpr time::duration retry_period = time::seconds(1);
  static constexpr unsigned failures_before_reset = 3;

  // All of them outlive the object, which outlives the usb::sockets that it is given to.
  template <class Pool>
  network_socket(Port& usb, Board& board, T& time, Pool& buffers, Adapter = {}) noexcept
      : usb_(&usb), board_(&board), timers_(&time), buffers_(buffers), driver_(usb, time) {}
  network_socket(const network_socket&) = delete;
  network_socket& operator=(const network_socket&) = delete;

  // Asks the firmware for the address that the Pi's own chip gets, before the first run(). It holds
  // the core as every question to the firmware does. An ecm_adapter has its own, and nothing is
  // asked.
  // Throws: what the firmware answered, as board::check(): `io_failure` (timed_out, io_failure) or
  // `invalid_argument` (unsupported).
  void start();

  // Keeps the chip running until `stop`. usb::sockets awaits it, so a program does not: a second
  // one at a time panics. It may run again. The chip goes on as it is when it has ended: receives
  // end by their own tokens, or with the usb_port's shutdown().
  // Throws: nothing of its own; `out_of_space` for a refused frame of its first two tasks.
  task<void> run(io::cancel_token stop);

  // Waits until the chip runs, beside run(): for mac() and capabilities(), which a network stack
  // needs, and which only an adapter that runs has. It looks every look_period. False when `stop`
  // came first. One coroutine frame.
  task<bool> started(io::cancel_token stop = {});

  // --- an io::packet_device: concepts.hpp, and the driver's failures and values ---
  // `io_failure` while there is no chip, or it does not run: not_connected, or io_failure from
  // the moment that it is pulled out until its hub says so.
  [[nodiscard]] auto receive(vtr::lease buffer, io::cancel_token stop = {}) noexcept {
    return driver_.receive(std::move(buffer), stop);
  }
  io::outcome<void> try_transmit(vtr::lease frame) {
    return driver_.try_transmit(std::move(frame));
  }
  // io::bounded_packet_device, as the driver says.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept { return driver_.has_room(frames); }
  // The Pi's from start() on; an adapter's once it has started.
  [[nodiscard]] io::mac_address mac() const noexcept { return driver_.mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return driver_.capabilities();
  }

  // Whether the cable is in, and the chip runs. link_changed() gives it if it changed since the
  // last call: one task asks. io::link_change (link_change.hpp) waits for a change.
  [[nodiscard]] bool link_up() const noexcept { return driver_.link_up(); }
  std::optional<bool> link_changed() noexcept { return driver_.link_changed(); }

  // True: the chip may be gone, and the socket never is for good. link_change asks this.
  [[nodiscard]] static constexpr bool ready() noexcept { return true; }
  // Whether the chip runs.
  [[nodiscard]] bool running() const noexcept { return driver_.ready() && !driver_.gone(); }
  // Why it does not, as the last start had it: not_connected before there was a chip. unsupported
  // and address_unavailable: an adapter that was left alone. invalid_argument: the Pi's own chip
  // has no address (start()), or a buffer is too small.
  [[nodiscard]] io::error last_failure() const noexcept { return last_failure_; }
  // Where it is plugged in, if it is.
  [[nodiscard]] std::optional<usb::socket> at() const noexcept {
    return present() ? std::optional(at_) : std::nullopt;
  }
  [[nodiscard]] const network_socket_stats& stats() const noexcept { return stats_; }
  // The driver, for its counts.
  [[nodiscard]] const driver_type& facts() const noexcept { return driver_; }

  // --- a taker of usb::sockets ---
  static constexpr bool may_wish_reset = true;
  static constexpr bool runs_in_sockets = true;
  bool connected(usb::socket at, const usb::device& found,
                 std::span<const std::byte> configuration) noexcept;
  task<void> disconnected(usb::socket at);
  usb::wish wish() noexcept { return std::exchange(wish_, usb::wish::none); }

private:
  [[nodiscard]] bool present() const noexcept { return has_ && !leaving_; }
  // The driver's own task, which follows the cable.
  [[gnu::noinline]] task<void> follow(io::cancel_token stop);
  // Starts the chip whenever it is there and does not run.
  [[gnu::noinline]] task<void> keep_up(io::cancel_token stop);
  // One start, from whatever state the driver is in.
  [[gnu::noinline]] task<io::result<void>> attempt(io::cancel_token stop);
  // What follows from a start that failed.
  void failed(io::error why) noexcept;

  Port* usb_;
  Board* board_;
  T* timers_;
  usb::buffer_source buffers_;
  usb::device dev_{};
  usb::socket at_{};
  io::linked_cancel_source* attempt_ = nullptr; // attempt()'s, while it runs
  bool has_ = false;                            // connected() took a device: dev_ and at_
  bool leaving_ = false;                        // it is gone, and disconnected() lets go of it
  bool stranger_ = false;                       // attempt()'s: it is no device for this driver
  bool kept_up_ = false;                        // run() runs
  std::uint8_t in_a_row_ = 0;                   // starts that failed
  time::instant retry_at_{};                    // no start before this
  usb::wish wish_ = usb::wish::none;
  io::error last_failure_ = io::error::not_connected;
  network_socket_stats stats_{};
  driver_type driver_;
};

template <class Port, class Board, class T, class Pool>
network_socket(Port&, Board&, T&, Pool&) -> network_socket<Port, Board, T>;
template <class Port, class Board, class T, class Pool, class Adapter>
network_socket(Port&, Board&, T&, Pool&, Adapter) -> network_socket<Port, Board, T, Adapter>;

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/network_socket_impl.hpp> // IWYU pragma: export
