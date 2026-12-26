// The hub class (USB 2.0 chapter 11): a hub's descriptor, its ports' status, power and
// reset, so a device behind a hub can be enumerated like one on the root port. The Pi 3B
// has one on board (in the LAN9514), and QEMU chains a usb-hub in front of a device that
// would take a bus's last free port.
//
// `hub_device<H, T, Pool>` drives a hub that `enumerate` found (device class 9): start() sets
// its first configuration, reads its hub descriptor, powers every port and waits the
// descriptor's power-on time; reset_port() resets one port (11.24.2.13: SET_FEATURE
// PORT_RESET, then GET_PORT_STATUS every 10 ms until C_PORT_RESET, at most
// `hub_reset_polls` times) and returns the speed of the device on it; enumerate_port()
// resets a port and enumerates its device, disabling the port again (disable_port) if that
// fails, so a device that never took its address cannot answer at address 0 beside the
// next one. Port changes are read by polling port_status(), or from the hub's status-change
// interrupt endpoint by the watcher in hub_watch.hpp.
//
// Calls may overlap (a port poll beside a reset): a request that reads takes a buffer of
// its own from the caller's pool for as long as it runs, and one without a data stage
// takes none. With the pool empty a read fails with no_buffer_space and is counted
// (no_buffer()); the caller waits before it asks again.
//
// Refused as unsupported over a controller that does not do it: a high-speed hub with a full-
// or low-speed device behind it (split transactions), a low-speed device behind a full-speed
// hub (PRE packets). A controller driver that reaches them (xHCI's, and DWC2's with
// dwc2::splits) says so with `static constexpr bool translates_transactions = true`
// (decisions 0091 and 0231), and then they are enumerated like any other. Hubs behind hubs
// beyond what the caller wires itself are not supported (each hub_device is one hub; a
// device behind it gets its own address from the caller).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb {

inline constexpr std::uint8_t class_hub = 9;
inline constexpr std::uint8_t hub_max_ports = 15; // what this driver keeps state for

// Whether controller driver H reaches full- and low-speed devices behind hubs (split
// transactions and PRE).
template <class H>
inline constexpr bool translates_transactions = requires { requires H::translates_transactions; };

namespace hub_feature { // 11.24.2, table 11-17
inline constexpr std::uint16_t port_connection = 0, port_enable = 1, port_suspend = 2,
                               port_over_current = 3, port_reset = 4, port_power = 8,
                               c_port_connection = 16, c_port_enable = 17, c_port_suspend = 18,
                               c_port_over_current = 19, c_port_reset = 20;
// The hub's own; each is also its bit in wHubChange.
inline constexpr std::uint16_t c_hub_local_power = 0, c_hub_over_current = 1;
} // namespace hub_feature

// The hub descriptor (11.23.2.1): the fields this driver uses.
struct hub_descriptor {
  std::uint8_t ports = 0;
  std::uint16_t characteristics = 0;
  std::uint8_t power_on_2ms = 0; // bPwrOn2PwrGood: power-on to power-good, 2 ms units
};
inline constexpr std::size_t hub_descriptor_min = 7;
// What start() asks for: a hub descriptor is 7 bytes plus two bitmaps of (ports + 1) bits,
// 11 bytes at 15 ports; a shorter answer is the whole descriptor.
inline constexpr std::uint16_t hub_descriptor_request = 16;

// Parses a hub descriptor: at least 7 bytes, bLength at least 7 and within `s`, type 0x29,
// 1 to 15 ports (more are not addressed by this driver: invalid).
[[nodiscard]] constexpr std::optional<hub_descriptor>
parse_hub_descriptor(std::span<const std::byte> s) noexcept {
  if (s.size() < hub_descriptor_min)
    return std::nullopt;
  const std::uint8_t len = detail::u8(s, 0);
  if (len < hub_descriptor_min || len > s.size() || detail::u8(s, 1) != descriptor::hub)
    return std::nullopt;
  hub_descriptor d;
  d.ports = detail::u8(s, 2);
  d.characteristics = detail::u16(s, 3);
  d.power_on_2ms = detail::u8(s, 5);
  if (d.ports == 0 || d.ports > hub_max_ports)
    return std::nullopt;
  return d;
}

// wPortStatus and wPortChange (11.24.2.7).
struct port_state {
  std::uint16_t status = 0, change = 0;
  [[nodiscard]] constexpr bool connected() const noexcept { return status & (1u << 0); }
  [[nodiscard]] constexpr bool enabled() const noexcept { return status & (1u << 1); }
  [[nodiscard]] constexpr bool over_current() const noexcept { return status & (1u << 3); }
  [[nodiscard]] constexpr bool resetting() const noexcept { return status & (1u << 4); }
  [[nodiscard]] constexpr bool powered() const noexcept { return status & (1u << 8); }
  [[nodiscard]] constexpr usb::speed speed() const noexcept {
    if (status & (1u << 9))
      return usb::speed::low;
    if (status & (1u << 10))
      return usb::speed::high;
    return usb::speed::full;
  }
  [[nodiscard]] constexpr bool reset_changed() const noexcept { return change & (1u << 4); }
  [[nodiscard]] constexpr bool connection_changed() const noexcept { return change & (1u << 0); }
  [[nodiscard]] constexpr bool over_current_changed() const noexcept { return change & (1u << 3); }
};
// wHubStatus and wHubChange (11.24.2.6).
struct hub_state {
  std::uint16_t status = 0, change = 0;
  [[nodiscard]] constexpr bool local_power_lost() const noexcept { return status & (1u << 0); }
  [[nodiscard]] constexpr bool over_current() const noexcept { return status & (1u << 1); }
  [[nodiscard]] constexpr bool over_current_changed() const noexcept { return change & (1u << 1); }
};
[[nodiscard]] constexpr std::optional<port_state>
parse_port_status(std::span<const std::byte> s) noexcept {
  if (s.size() != 4)
    return std::nullopt;
  return port_state{detail::u16(s, 0), detail::u16(s, 2)};
}

// Requests (11.24.2): the hub's descriptor, status and changes; a port's status; a port
// feature set or cleared.
constexpr setup_packet get_hub_status() noexcept {
  return {request_type::in | request_type::class_ | request_type::to_device, request::get_status, 0,
          0, 4};
}
constexpr setup_packet clear_hub_feature(std::uint16_t feature) noexcept {
  return {request_type::class_ | request_type::to_device, request::clear_feature, feature, 0, 0};
}
constexpr setup_packet get_hub_descriptor(std::uint16_t length) noexcept {
  return {request_type::in | request_type::class_ | request_type::to_device,
          request::get_descriptor, std::uint16_t{descriptor::hub} << 8, 0, length};
}
constexpr setup_packet get_port_status(std::uint8_t port) noexcept {
  return {request_type::in | request_type::class_ | request_type::to_other, request::get_status, 0,
          port, 4};
}
constexpr setup_packet set_port_feature(std::uint8_t port, std::uint16_t feature) noexcept {
  return {request_type::class_ | request_type::to_other, request::set_feature, feature, port, 0};
}
constexpr setup_packet clear_port_feature(std::uint8_t port, std::uint16_t feature) noexcept {
  return {request_type::class_ | request_type::to_other, request::clear_feature, feature, port, 0};
}
// CLEAR_TT_BUFFER (11.24.2.3): the hub's transaction translator `tt` (1 for a hub with one, or
// one used as such) drops the bulk or control packet it has of `buffer`, the value that
// tt_buffer() gives. A control endpoint's packets are of either direction: a request for each.
inline constexpr std::uint8_t request_clear_tt_buffer = 8;
inline constexpr std::uint16_t tt_buffer_in = 1u << 15;
constexpr std::uint16_t tt_buffer(const pipe& of) noexcept {
  const bool in = of.type != transfer_type::control && of.dir == direction::in;
  return static_cast<std::uint16_t>((of.endpoint & 0xfu) | (of.address & 0x7fu) << 4 |
                                    static_cast<unsigned>(of.type) << 11 |
                                    (in ? tt_buffer_in : 0u));
}
constexpr setup_packet clear_tt_buffer(std::uint16_t buffer, std::uint8_t tt) noexcept {
  return {request_type::class_ | request_type::to_other, request_clear_tt_buffer, buffer, tt, 0};
}

// GET_PORT_STATUS polls after SET_FEATURE(PORT_RESET), 10 ms apart: a port in reset for
// 10 to 20 ms (7.1.7.5 TDRSTR: `hub_reset_longest`) has finished well within them.
inline constexpr int hub_reset_polls = 10;
inline constexpr time::duration hub_reset_poll = time::milliseconds(10);
inline constexpr time::duration hub_reset_longest = time::milliseconds(20);

// Pool: anything whose try_acquire() gives a lease (empty when none is free), of at least
// `scratch_bytes` (64) and room for the hub's configuration in whole control packets. It
// outlives the hub.
template <host_controller H, io::timer_service T, class Pool>
class hub_device {
public:
  using host_type = H;
  using timer_type = T;

  hub_device(H& h, T& timers, Pool& pool) noexcept : h_(&h), timers_(&timers), pool_(&pool) {}
  hub_device(const hub_device&) = delete;
  hub_device& operator=(const hub_device&) = delete;
  ~hub_device() {
    if (in_flight_ != 0) [[unlikely]]
      vtr::panic("usb: a hub was destroyed while a request ran (await the request first)");
    if constexpr (shares_bus<H>) {
      forget_ports();
      if (dev_ != nullptr)
        h_->hub_leaves(&dev_->ep0);
    }
  }

  // Brings up hub `d` (enumerated; it stays where it is while the hub is used). Errors:
  // unsupported for a device that is not a hub, no_buffer_space for an empty pool,
  // io_failure for a hub descriptor that does not parse, the requests' errors (host.hpp);
  // invalid_argument for a pool of smaller buffers, and while a request of an earlier start
  // is in flight.
  [[gnu::noinline]] task<io::result<void>> start(device& d, io::cancel_token stop) {
    if (busy())
      co_return std::unexpected(io::error::invalid_argument);
    if constexpr (shares_bus<H>)
      if (h_->asks(d.ep0.address)) // a hub_device that it had before left a port behind
        co_return std::unexpected(io::error::invalid_argument);
    ready_ = false;
    // The hub was reset, and its ports with it.
    if constexpr (shares_bus<H>) {
      forget_ports();
      if (dev_ != nullptr)
        h_->hub_leaves(&dev_->ep0);
      dev_ = &d;
      h_->hub_starts(d.ep0);
    } else {
      at_zero_ = 0;
    }
    if (d.descriptor.device_class != class_hub)
      co_return std::unexpected(io::error::unsupported);
    vtr::lease buf = acquire();
    if (buf.empty())
      co_return std::unexpected(io::error::no_buffer_space);
    if (buf.capacity() < scratch_bytes)
      co_return std::unexpected(io::error::invalid_argument);
    const in_use guard(in_flight_);
    dev_ = &d;
    auto head = co_await read_configuration(*h_, *timers_, d, 0, buf, stop);
    if (!head)
      co_return std::unexpected(head.error());
    if (auto r = co_await request(set_configuration(head->value), stop); !r)
      co_return std::unexpected(r.error());
    buf.clear();
    auto c = co_await control(*h_, *timers_, d.ep0, get_hub_descriptor(hub_descriptor_request),
                              std::move(buf), stop);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    const auto desc = parse_hub_descriptor(c.buffer.bytes());
    c.buffer.reset();
    if (!desc)
      co_return std::unexpected(io::error::io_failure);
    desc_ = *desc;
    for (std::uint8_t p = 1; p <= desc_.ports; ++p)
      if (auto r = co_await request(set_port_feature(p, hub_feature::port_power), stop); !r)
        co_return std::unexpected(r.error());
    // Power-on to power-good (bPwrOn2PwrGood), then the device's own 100 ms (7.1.7.3).
    const auto wait = time::milliseconds(2 * desc_.power_on_2ms + 100);
    if (auto r = co_await timers_->sleep_until(timers_->now() + wait, stop); !r)
      co_return std::unexpected(r.error());
    ready_ = true;
    co_return io::result<void>{};
  }

  // Takes the hub out of use (after it was lost, before it is started again): later requests
  // fail with closed. One in flight ends as it does.
  void stop() noexcept { ready_ = false; }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] bool busy() const noexcept {
    if constexpr (shares_bus<H>)
      if (dev_ != nullptr && h_->asks(&dev_->ep0))
        return true;
    return in_flight_ != 0;
  }
  // Reads refused because the pool was empty.
  [[nodiscard]] std::uint32_t no_buffer() const noexcept { return no_buffer_; }
  [[nodiscard]] std::uint8_t ports() const noexcept { return desc_.ports; }
  [[nodiscard]] const hub_descriptor& descriptor() const noexcept { return desc_; }

  // The controller, the timers and the pool the hub was made with, and the hub's device
  // (after start()): for the watcher in hub_watch.hpp.
  [[nodiscard]] H& host() const noexcept { return *h_; }
  [[nodiscard]] T& timers() const noexcept { return *timers_; }
  [[nodiscard]] device& dev() const noexcept { return *dev_; }
  // A buffer of the pool, empty (and counted) when there is none.
  [[nodiscard]] vtr::lease acquire() noexcept {
    vtr::lease buf = pool_->try_acquire();
    no_buffer_ += buf.empty();
    return buf;
  }

  // Port `port` (1 to ports()): its status and change bits. invalid_argument for another
  // port, closed before start(), no_buffer_space with the pool empty.
  task<io::result<port_state>> port_status(std::uint8_t port, io::cancel_token stop) {
    return read_status(get_port_status(port), port >= 1 && port <= desc_.ports, stop);
  }

  // The hub's own status and change bits, and a change bit of it acknowledged
  // (hub_feature::c_hub_...). Errors as port_status.
  task<io::result<hub_state>> status(io::cancel_token stop) {
    const auto s = co_await read_status(get_hub_status(), true, stop);
    if (!s)
      co_return std::unexpected(s.error());
    co_return hub_state{s->status, s->change};
  }
  task<io::result<void>> clear_change(std::uint16_t feature, io::cancel_token stop) {
    if (!ready_)
      co_return std::unexpected(io::error::closed);
    co_return co_await request(clear_hub_feature(feature), stop);
  }

  // Sets or clears a feature of port `port` (hub_feature: a change bit acknowledged, the
  // port's power). Errors as port_status, without a buffer.
  task<io::result<void>> port_feature(std::uint8_t port, std::uint16_t feature, bool on,
                                      io::cancel_token stop) {
    if (!ready_)
      co_return std::unexpected(io::error::closed);
    if (port == 0 || port > desc_.ports)
      co_return std::unexpected(io::error::invalid_argument);
    co_return co_await request(
        on ? set_port_feature(port, feature) : clear_port_feature(port, feature), stop);
  }

  // Resets port `port` and returns the speed of the device on it, which then answers at
  // address 0 (enumerate it next). not_connected without a device; io_failure if the
  // reset does not finish within hub_reset_polls polls or leaves the port disabled;
  // unsupported for a device this driver cannot reach through the hub (split or PRE). After an
  // error of a request or a cancel the reset may have been done all the same, and the device be
  // at address 0: the caller disables the port (disable_port) before another one is reset, as
  // it does for a device whose enumeration fails. enumerate_port() does both. Not on a
  // shared_bus, which could not know of it.
  task<io::result<speed>> reset_port(std::uint8_t port, io::cancel_token stop)
    requires(!shares_bus<H>)
  {
    return reset(port, false, stop);
  }

  // Disables port `port` (ClearPortFeature(PORT_ENABLE), 11.24.2.2): its device no longer
  // sees traffic, so it cannot answer at address 0 when the next port's device does. It is
  // noinline to keep its frame out of its callers', which seldom need it.
  [[gnu::noinline]] task<io::result<void>> disable_port(std::uint8_t port, io::cancel_token stop) {
    return port_feature(port, hub_feature::port_enable, false, stop);
  }

  // Resets port `port` and enumerates its device at `address` (enumerate's arguments). If that
  // fails once the reset was asked for, the port is disabled: its device would otherwise go on
  // answering at address 0 beside the next port's. That is done after a cancel too, so a
  // canceled call may take the hub's answer longer (request_limit for a hub that is silent).
  // Errors: reset_port's and enumerate's (the disable's own failure is not reported over
  // them). When the disable fails, or a coroutine frame is refused (which throws
  // vtr::out_of_space), the device may still be at address 0: the next call, for another port,
  // disables this one first and fails if it cannot. Nothing does so for a port that is not
  // this hub's: call again, or disable_port(), before one of those is reset, or give the hubs
  // and root ports of the controller one shared_bus.
  [[gnu::noinline]] task<io::result<void>> enumerate_port(std::uint8_t port, std::uint8_t address,
                                                          vtr::lease& scratch, device& d,
                                                          io::cancel_token stop)
    requires(!shares_bus<H>)
  {
    const in_use guard(in_flight_);
    if (at_zero_ != 0 && at_zero_ != port) {
      if (auto r = co_await disable_port(at_zero_, stop); !r)
        co_return r;
    }
    auto s = co_await reset(port, true, stop);
    io::result<void> r{};
    if (s)
      r = co_await enumerate(*h_, *timers_, *s, address, scratch, d, stop);
    else
      r = std::unexpected(s.error());
    if (!r && at_zero_ == port) {
      if (!s) // a port does not leave its reset for a disable: it ends first
        (void)co_await timers_->sleep_until(timers_->now() + hub_reset_longest, {});
      if (const auto off = co_await disable_port(port, {}); !off)
        co_return r;
    }
    at_zero_ = 0;
    co_return r;
  }

  // The same on a shared_bus, where `address` 0 asks for the highest one that is free. It waits
  // while another device is enumerated on that bus, for as long as that one takes, and what it
  // leaves at address 0 is turned off before any other on the bus, be it this hub's or not. The
  // address is in use until forget(port), or until this is called again for the port, whose
  // former `device` nothing uses by then. Errors, further: invalid_argument for an address in
  // use, no_buffer_space with all in use, and those of a hub that owes such a port.
  [[gnu::noinline]] task<io::result<void>> enumerate_port(std::uint8_t port, std::uint8_t address,
                                                          vtr::lease& scratch, device& found,
                                                          io::cancel_token stop)
    requires shares_bus<H>
  {
    const in_use guard(in_flight_);
    if (!ready_)
      co_return std::unexpected(io::error::closed);
    if (port == 0 || port > desc_.ports)
      co_return std::unexpected(io::error::invalid_argument);
    if (auto r = co_await h_->hold(*timers_, &dev_->ep0, port, addresses_.of[port], stop); !r)
      co_return r;
    const typename H::turn turn(*h_);
    const auto chosen = h_->choose(address, addresses_.of[port]);
    if (!chosen)
      co_return std::unexpected(chosen.error());
    auto s = co_await reset(port, true, stop);
    if (h_->owes(&dev_->ep0, port)) // the reset was asked for: the port's former device is gone
      forget(port);
    io::result<void> r{};
    if (s) {
      h_->write_to(addresses_.of[port]);
      r = co_await enumerate(*h_, *timers_, *s, *chosen, scratch, found, stop);
    } else {
      r = std::unexpected(s.error());
    }
    if (!r && (turn.given() || h_->owes(&dev_->ep0, port))) {
      if (!s) // as above
        (void)co_await timers_->sleep_until(timers_->now() + hub_reset_longest, {});
      if (const auto off = co_await disable_port(port, {}); !off)
        co_return r;
      if (turn.given())
        forget(port);
      else
        h_->turned_off();
    }
    co_return r;
  }
  // The device on `port` is gone, and nothing uses its `device` any more: its address may be
  // given to another one.
  void forget(std::uint8_t port) noexcept
    requires shares_bus<H>
  {
    if (port <= hub_max_ports)
      h_->give_back(std::exchange(addresses_.of[port], std::uint8_t{0}));
  }

private:
  void forget_ports() noexcept
    requires shares_bus<H>
  {
    for (std::uint8_t p = 1; p <= hub_max_ports; ++p)
      forget(p);
  }

  // reset_port()'s work. `mark`: the port is written down as one whose device may be at address
  // 0, from the request on.
  task<io::result<speed>> reset(std::uint8_t port, bool mark, io::cancel_token stop) {
    const in_use guard(in_flight_); // for the waits between the requests
    auto st = co_await port_status(port, stop);
    if (!st)
      co_return std::unexpected(st.error());
    if (!st->connected())
      co_return std::unexpected(io::error::not_connected);
    if (st->connection_changed())
      if (auto r = co_await request(clear_port_feature(port, hub_feature::c_port_connection), stop);
          !r)
        co_return std::unexpected(r.error());
    if constexpr (shares_bus<H>)
      h_->left_at(dev_->ep0, port);
    else if (mark)
      at_zero_ = port;
    if (auto r = co_await request(set_port_feature(port, hub_feature::port_reset), stop); !r)
      co_return std::unexpected(r.error());
    bool done = false;
    for (int i = 0; i < hub_reset_polls && !done; ++i) {
      if (auto r = co_await timers_->sleep_until(timers_->now() + hub_reset_poll, stop); !r)
        co_return std::unexpected(r.error());
      st = co_await port_status(port, stop);
      if (!st && st.error() == io::error::no_buffer_space)
        continue; // the port is still in reset: it is looked at again
      if (!st)
        co_return std::unexpected(st.error());
      done = st->reset_changed() && !st->resetting();
    }
    if (!done)
      co_return std::unexpected(io::error::io_failure);
    if (auto r = co_await request(clear_port_feature(port, hub_feature::c_port_reset), stop); !r)
      co_return std::unexpected(r.error());
    if (!st->connected())
      co_return std::unexpected(io::error::not_connected);
    if (!st->enabled())
      co_return std::unexpected(io::error::io_failure);
    const usb::speed s = st->speed();
    if (!translates_transactions<H> &&
        ((dev_->speed == usb::speed::high && s != usb::speed::high) || s == usb::speed::low))
      co_return std::unexpected(io::error::unsupported);
    if (auto r = co_await timers_->sleep_until(timers_->now() + reset_recovery, stop); !r)
      co_return std::unexpected(r.error());
    co_return s;
  }

  // Counts a request or a reset for as long as its coroutine is there.
  struct in_use {
    explicit in_use(std::uint16_t& counter) noexcept : count(&counter) { ++counter; }
    in_use(const in_use&) = delete;
    in_use& operator=(const in_use&) = delete;
    ~in_use() { --*count; }
    std::uint16_t* count;
  };

  // A GET_STATUS and its four bytes (a port's and the hub's have one layout), in a buffer of
  // its own; `valid`: the request is for a port the hub has.
  task<io::result<port_state>> read_status(setup_packet s, bool valid, io::cancel_token stop) {
    if (!ready_)
      co_return std::unexpected(io::error::closed);
    if (!valid)
      co_return std::unexpected(io::error::invalid_argument);
    vtr::lease buf = acquire();
    if (buf.empty())
      co_return std::unexpected(io::error::no_buffer_space);
    const in_use guard(in_flight_);
    buf.clear();
    const auto c = co_await control(*h_, *timers_, dev_->ep0, s, std::move(buf), stop);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    const auto state = parse_port_status(c.buffer.bytes());
    if (!state)
      co_return std::unexpected(io::error::io_failure);
    co_return *state;
  }

  // One request without a data stage on the hub's control pipe (the controller runs a
  // pipe's requests in order).
  task<io::result<void>> request(setup_packet s, io::cancel_token stop) {
    const in_use guard(in_flight_);
    const auto c = co_await control(*h_, *timers_, dev_->ep0, s, vtr::lease{}, stop);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    co_return io::result<void>{};
  }

  H* h_;
  T* timers_;
  Pool* pool_;
  device* dev_ = nullptr;
  std::uint32_t no_buffer_ = 0;
  hub_descriptor desc_{};
  std::uint16_t in_flight_ = 0;
  bool ready_ = false;
  // The port whose device may be at address 0, from enumerate_port()'s reset of it until the
  // device has its address or the port is disabled; or 0. (On a shared_bus that knows it.)
  std::uint8_t at_zero_ = 0;
  // The addresses of the devices on the ports, or 0, on a shared_bus only: forget() has them
  // given back.
  struct no_addresses {};
  struct port_addresses {
    std::array<std::uint8_t, hub_max_ports + 1> of{};
  };
  [[no_unique_address]] std::conditional_t<shares_bus<H>, port_addresses, no_addresses>
      addresses_{};
};

} // namespace vtr::usb
