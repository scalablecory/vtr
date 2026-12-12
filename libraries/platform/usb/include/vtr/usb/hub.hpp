// The hub class (USB 2.0 chapter 11): a hub's descriptor, its ports' status, power and
// reset, so a device behind a hub can be enumerated like one on the root port. The Pi 3B
// has one on board (in the LAN9514), and QEMU chains a usb-hub in front of a device that
// would take a bus's last free port.
//
// `hub_device<H, T>` drives a hub that `enumerate` found (device class 9): start() sets
// its first configuration, reads its hub descriptor, powers every port and waits the
// descriptor's power-on time; reset_port() resets one port (11.24.2.13: SET_FEATURE
// PORT_RESET, then GET_PORT_STATUS every 10 ms until C_PORT_RESET, at most
// `hub_reset_polls` times) and returns the speed of the device on it. Port changes are
// read by polling port_status(); the hub's status-change interrupt endpoint is not used.
//
// Not supported: a high-speed hub with a full- or low-speed device behind it (split
// transactions: unsupported), a low-speed device behind a full-speed hub (PRE packets:
// unsupported), hubs behind hubs beyond what the caller wires itself (each hub_device is
// one hub; a device behind it gets its own address from the caller).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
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

namespace hub_feature { // 11.24.2, table 11-17
inline constexpr std::uint16_t port_connection = 0, port_enable = 1, port_suspend = 2,
                               port_over_current = 3, port_reset = 4, port_power = 8,
                               c_port_connection = 16, c_port_enable = 17, c_port_suspend = 18,
                               c_port_over_current = 19, c_port_reset = 20;
}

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
};
[[nodiscard]] constexpr std::optional<port_state>
parse_port_status(std::span<const std::byte> s) noexcept {
  if (s.size() != 4)
    return std::nullopt;
  return port_state{detail::u16(s, 0), detail::u16(s, 2)};
}

// Requests (11.24.2): the hub's descriptor; a port's status; a port feature set or cleared.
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

// GET_PORT_STATUS polls after SET_FEATURE(PORT_RESET), 10 ms apart: a port in reset for
// 10 to 20 ms (7.1.7.5 TDRSTR) has finished well within them.
inline constexpr int hub_reset_polls = 10;
inline constexpr time::duration hub_reset_poll = time::milliseconds(10);

template <host_controller H, io::timer_service T>
class hub_device {
public:
  hub_device(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {}
  hub_device(const hub_device&) = delete;
  hub_device& operator=(const hub_device&) = delete;

  // Brings up hub `d` (enumerated; it stays where it is while the hub is used).
  // `scratch`: at least 64 bytes, kept for the hub's requests. Errors: unsupported for a
  // device that is not a hub, io_failure for a hub descriptor that does not parse, the
  // requests' errors (host.hpp).
  task<io::result<void>> start(device& d, vtr::lease scratch, io::cancel_token stop) {
    if (scratch.capacity() < scratch_bytes)
      co_return std::unexpected(io::error::invalid_argument);
    if (d.descriptor.device_class != class_hub)
      co_return std::unexpected(io::error::unsupported);
    dev_ = &d;
    buf_ = std::move(scratch);
    auto head = co_await read_configuration(*h_, *timers_, d, 0, buf_, stop);
    if (!head)
      co_return std::unexpected(head.error());
    if (auto r = co_await request(set_configuration(head->value), stop); !r)
      co_return std::unexpected(r.error());
    if (auto r = co_await request(get_hub_descriptor(hub_descriptor_request), stop); !r)
      co_return std::unexpected(r.error());
    const auto desc = parse_hub_descriptor(buf_.bytes());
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

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] std::uint8_t ports() const noexcept { return desc_.ports; }
  [[nodiscard]] const hub_descriptor& descriptor() const noexcept { return desc_; }

  // Port `port` (1 to ports()): its status and change bits. invalid_argument for another
  // port, closed before start().
  task<io::result<port_state>> port_status(std::uint8_t port, io::cancel_token stop) {
    if (!ready_)
      co_return std::unexpected(io::error::closed);
    if (port == 0 || port > desc_.ports)
      co_return std::unexpected(io::error::invalid_argument);
    if (auto r = co_await request(get_port_status(port), stop); !r)
      co_return std::unexpected(r.error());
    const auto s = parse_port_status(buf_.bytes());
    if (!s)
      co_return std::unexpected(io::error::io_failure);
    co_return *s;
  }

  // Resets port `port` and returns the speed of the device on it, which then answers at
  // address 0 (enumerate it next). not_connected without a device; io_failure if the
  // reset does not finish within hub_reset_polls polls or leaves the port disabled;
  // unsupported for a device this driver cannot reach through the hub (split or PRE).
  task<io::result<speed>> reset_port(std::uint8_t port, io::cancel_token stop) {
    auto st = co_await port_status(port, stop);
    if (!st)
      co_return std::unexpected(st.error());
    if (!st->connected())
      co_return std::unexpected(io::error::not_connected);
    if (st->connection_changed())
      if (auto r = co_await request(clear_port_feature(port, hub_feature::c_port_connection), stop);
          !r)
        co_return std::unexpected(r.error());
    if (auto r = co_await request(set_port_feature(port, hub_feature::port_reset), stop); !r)
      co_return std::unexpected(r.error());
    bool done = false;
    for (int i = 0; i < hub_reset_polls && !done; ++i) {
      if (auto r = co_await timers_->sleep_until(timers_->now() + hub_reset_poll, stop); !r)
        co_return std::unexpected(r.error());
      st = co_await port_status(port, stop);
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
    if ((dev_->speed == usb::speed::high && s != usb::speed::high) || s == usb::speed::low)
      co_return std::unexpected(io::error::unsupported);
    if (auto r = co_await timers_->sleep_until(timers_->now() + reset_recovery, stop); !r)
      co_return std::unexpected(r.error());
    co_return s;
  }

private:
  // One request on the hub's control pipe, with the hub's buffer (its active region: what
  // an IN returned).
  task<io::result<void>> request(setup_packet s, io::cancel_token stop) {
    buf_.clear();
    auto c = co_await control(*h_, *timers_, dev_->ep0, s, std::move(buf_), stop);
    buf_ = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    co_return io::result<void>{};
  }

  H* h_;
  T* timers_;
  device* dev_ = nullptr;
  vtr::lease buf_{};
  hub_descriptor desc_{};
  bool ready_ = false;
};

} // namespace vtr::usb
