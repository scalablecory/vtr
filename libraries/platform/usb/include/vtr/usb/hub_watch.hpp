// Hot-plug on every port of a hub (USB 2.0 11.12): the hub's status-change endpoint read,
// each change it reports acknowledged, and the composition told what came and what went.
//
// `hub_watcher<Hub, Sink>` watches a started hub_device. run() first looks at every port
// (devices that were there before it), then reads the status-change endpoint: an interrupt
// IN whose report is a bitmap, bit 0 the hub and bit n port n (11.12.4), and which the hub
// does not answer while nothing changed. For a port in the report it reads the port's
// status, then:
//  - a device that was known and is lost (a connection change, no connection, or the port
//    disabled by the hub after an error) is reported to `Sink::disconnected`, then the
//    port is disabled (ClearPortFeature(PORT_ENABLE)), so a controller that keeps a record
//    of the device drops it;
//  - every change bit is cleared (the hub reports the port until they all are);
//  - a device now there is waited for through its debounce (100 ms without a connection
//    change, 7.1.7.3), then given to `Sink::connected`, once per connection. The sink
//    resets and enumerates it (hub_device::enumerate_port) at an address it chose. One it
//    does not take is left behind a disabled port until it is plugged again;
//  - an over-current change is counted, and the port powered again once the condition is
//    gone (11.12.5).
// Bit 0: the hub's own status is read and its changes cleared; after the hub's
// over-current every port is powered again and looked at.
//
// One port is handled at a time, and the sink's tasks run inside run(): while they do, no
// change is read (the hub keeps them). Nothing else may reset the hub's ports or clear
// their changes while run() runs (hub_path does: it is not for the same hub).
//
// What the hub sends is untrusted. A report too short for the hub's ports, or naming only
// ports it does not have, is counted and answered with a look at every port. After
// `hub_read_tries` failed reads in a row (a STALL, cleared each time, or an error), or for
// a hub without the endpoint, run() falls back to a look at every port each
// `hub_poll_period`, until it ends (polling()). A port whose requests fail is tried
// `hub_port_tries` times and then left until the hub reports it again. Every pass waits
// the endpoint's interval, so a hub that always reports is not a spin.
//
// Each read takes a buffer from the hub's pool, and the status-change read keeps its own for
// as long as nothing changes (on a controller that does not report NAKs, xHCI). The pool
// needs that one and one more; with it empty, run() waits and tries again.
//
// A look at a port or at the hub, the first read's search for the endpoint and a halt's clear
// take a coroutine frame each, for as long as they last, and not a part of run()'s. With no
// memory for one, run() goes on with the other ports, waits `hub_poll_period` and does it again
// (`no_memory`): a sink is told again what it could not be told. So a device that the sink has no
// memory for holds up no other.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb {

inline constexpr std::uint16_t hub_change_packet = 64; // the largest endpoint taken
inline constexpr int hub_read_tries = 3;
inline constexpr int hub_port_tries = 3;
inline constexpr time::duration hub_poll_period = time::milliseconds(250);

// The status-change endpoint of a hub's configuration: the first interrupt IN endpoint of
// a hub interface's first alternate setting, of at most hub_change_packet bytes.
constexpr std::optional<endpoint_descriptor>
find_change_endpoint(std::span<const std::byte> config) noexcept {
  descriptor_walker w(config);
  bool in_hub = false;
  while (const auto v = w.next()) {
    if (const auto i = parse_interface(*v)) {
      in_hub = i->interface_class == class_hub && i->alternate == 0;
      continue;
    }
    if (const auto e = parse_endpoint(*v); in_hub && e && e->type == transfer_type::interrupt &&
                                           e->dir() == direction::in &&
                                           e->max_packet <= hub_change_packet)
      return e;
  }
  return std::nullopt;
}

// A status-change report of a hub with `ports` ports (1 to hub_max_ports): bit 0 the hub,
// bit n port n. Nothing for one that is too short, or that names only ports the hub does
// not have; bytes past the bitmap are ignored.
constexpr std::optional<std::uint16_t> parse_hub_changes(std::span<const std::byte> report,
                                                         std::uint8_t ports) noexcept {
  const std::size_t size = (std::size_t{ports} + 8) / 8;
  if (report.size() < size)
    return std::nullopt;
  const std::uint16_t bits = size == 1 ? detail::u8(report, 0) : detail::u16(report, 0);
  const auto named = static_cast<std::uint16_t>(bits & ((2u << ports) - 1));
  if (bits != 0 && named == 0)
    return std::nullopt;
  return named;
}

// The time between two reads of an interrupt endpoint (9.6.6: 1 ms units at full and low
// speed, 2^(n-1) microframes at high speed), at most 256 ms.
constexpr time::duration interrupt_period(speed at, std::uint8_t interval) noexcept {
  const unsigned n = interval == 0 ? 1 : interval;
  if (at == speed::full || at == speed::low)
    return time::milliseconds(n);
  return time::microseconds(125ll << (n > 12 ? 11 : n - 1));
}

// What hears of a hub's devices. connected(port, stop): a device is on `port`, not yet
// reset; true if it is taken (enumerated and driven), false to leave it. disconnected(port):
// a device it took is gone; when the task ends nothing of it is in use (its transfers have
// completed). Neither throws anything but vtr::out_of_space, for a coroutine frame that is
// refused: it is called again.
template <class S>
concept hub_sink = requires(S& s, std::uint8_t port, io::cancel_token stop) {
  { s.connected(port, stop) } -> std::same_as<task<bool>>;
  { s.disconnected(port) } -> std::same_as<task<void>>;
};

// A sink that says `static constexpr bool may_wish_looks = true;`: its watcher has look_at().
template <class S>
concept looks_wished = requires { requires S::may_wish_looks; };

namespace detail {
// What look_at() ends: a read that a controller which does not report NAKs would keep.
struct read_wake {
  io::linked_cancel_source* reading = nullptr; // while there is one
};
struct no_read_wake {};
// The token of a read, which look_at() may cancel too, and one that it does not.
class woken_read {
public:
  woken_read(read_wake& wake, io::cancel_token stop) noexcept : wake_(&wake), source_(stop) {
    wake.reading = &source_;
  }
  woken_read(const woken_read&) = delete;
  woken_read& operator=(const woken_read&) = delete;
  ~woken_read() { wake_->reading = nullptr; }
  io::cancel_token token() noexcept { return source_.token(); }

private:
  read_wake* wake_;
  io::linked_cancel_source source_;
};
struct plain_read {
  plain_read(no_read_wake&, io::cancel_token stop) noexcept : stop_(stop) {}
  io::cancel_token token() const noexcept { return stop_; }
  io::cancel_token stop_;
};
} // namespace detail

// What a hub_watcher saw.
struct hub_watch_stats {
  std::uint64_t reports = 0;       // status-change reports read
  std::uint64_t bad_reports = 0;   // of them, those that did not parse
  std::uint64_t connects = 0;      // devices given to the sink
  std::uint64_t refused = 0;       // of them, those it did not take
  std::uint64_t disconnects = 0;   // devices lost (taken or not)
  std::uint64_t over_currents = 0; // over-current changes, the ports' and the hub's
  std::uint64_t hub_changes = 0;   // changes of the hub itself
  std::uint64_t halts = 0;         // halted status-change endpoints cleared
  std::uint64_t read_errors = 0;   // status-change reads that failed (a STALL too)
  std::uint64_t port_errors = 0;   // ports whose requests failed (then tried again)
  std::uint64_t no_memory = 0;     // looks and reads a refused frame ended (done again)
};

// Hub: a hub_device. The hub and the sink outlive the watcher.
template <class Hub, hub_sink Sink>
class hub_watcher {
public:
  hub_watcher(Hub& hub, Sink& sink) noexcept : hub_(&hub), sink_(&sink) {}
  hub_watcher(const hub_watcher&) = delete;
  hub_watcher& operator=(const hub_watcher&) = delete;

  // Watches the hub (started: closed otherwise) until `stop` (canceled: the devices stay,
  // and the sink is not told) or until the hub is lost (not_connected or closed: the sink
  // is told that every device it took is gone; one it has no memory to be told of again each
  // hub_poll_period until `stop`, and taken() then has those it was not told of). One run at a
  // time.
  task<io::error> run(io::cancel_token stop);

  // Looks at port `port` soon, though the hub reports nothing of it. For one that was turned off
  // (disable_port): its device is told as gone, and then met anew. A pass that is just looking at
  // that port may miss it.
  void look_at(std::uint8_t port) noexcept
    requires looks_wished<Sink>
  {
    pending_ |= static_cast<std::uint16_t>(1u << port);
    if (wake_.reading != nullptr)
      wake_.reading->source().request_cancel();
  }

  [[nodiscard]] const hub_watch_stats& stats() const noexcept { return stats_; }
  // The status-change endpoint is not used: the ports are looked at one by one.
  [[nodiscard]] bool polling() const noexcept { return polling_; }
  // Bit n: the sink has the device on port n.
  [[nodiscard]] std::uint16_t taken() const noexcept { return taken_; }

private:
  // Whether `e` ends the watch: the hub is gone, or run() was stopped.
  static constexpr bool ends(io::error e) noexcept {
    return e == io::error::not_connected || e == io::error::closed || e == io::error::canceled;
  }
  std::uint16_t every_port() const noexcept {
    return static_cast<std::uint16_t>((2u << hub_->ports()) - 2);
  }

  // Each returns an error of ends() only.
  task<io::error> watch(io::cancel_token stop);
  task<io::result<void>> read_changes(io::cancel_token stop);
  io::result<void> read_failed(io::error e) noexcept;
  task<io::result<void>> handle_pending(io::cancel_token stop);

  // Each returns whatever failed. `noinline` keeps Clang from putting the frame of one that is
  // made into a variable in its caller's (a call that is inlined it may put there).
  [[gnu::noinline]] task<io::result<void>> look(std::uint8_t port, io::cancel_token stop);
  [[gnu::noinline]] task<io::result<void>> look_at_hub(io::cancel_token stop);
  [[gnu::noinline]] task<void> lose(std::uint8_t port);

  Hub* hub_;
  Sink* sink_;
  pipe changes_{};                  // the status-change endpoint
  std::uint8_t change_address_ = 0; // its address, 0 until it is found
  time::duration period_{};         // between two of its reads
  std::uint16_t pending_ = 0;       // bits to handle (as in a report)
  std::uint16_t seen_ = 0;          // ports whose device was given to the sink
  std::uint16_t taken_ = 0;         // of them, those it took
  int failed_reads_ = 0;            // in a row
  int failed_looks_ = 0;            // passes over pending_ in a row with a failed port
  bool polling_ = false;
  hub_watch_stats stats_{};
  using wake_type = std::conditional_t<looks_wished<Sink>, detail::read_wake, detail::no_read_wake>;
  using read_type = std::conditional_t<looks_wished<Sink>, detail::woken_read, detail::plain_read>;
  [[no_unique_address]] wake_type wake_{};
};

} // namespace vtr::usb

#include <vtr/usb/detail/hub_watch_impl.hpp> // IWYU pragma: export
