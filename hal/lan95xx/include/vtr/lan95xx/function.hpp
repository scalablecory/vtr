// Finding a LAN95xx Ethernet function: the vendor and product IDs of the family, and the
// interface with a bulk IN, a bulk OUT and an interrupt IN endpoint in a configuration
// descriptor (USB 2.0 9.6; the endpoints the LAN9500/LAN9512/LAN9514 datasheets list).
// The configuration bytes are the device's, and untrusted: find_function takes them
// through usb::descriptor_walker, which bounds every descriptor.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::lan95xx {

inline constexpr std::uint16_t vendor_smsc = 0x0424;
// The Ethernet functions of the family: LAN9500, LAN9500A, LAN9512/LAN9514, LAN9505(A).
inline constexpr std::uint16_t products[] = {0x9500, 0x9e00, 0xec00, 0x9505, 0x9e01};

// What find_function found: the Ethernet function's interface and endpoints.
struct function {
  std::uint8_t configuration = 0;
  std::uint8_t interface = 0;
  usb::endpoint_descriptor bulk_in{}, bulk_out{}, notify{};
};

constexpr bool is_lan95xx(const usb::device_descriptor& descriptor) noexcept {
  if (descriptor.vendor != vendor_smsc)
    return false;
  for (auto p : products)
    if (descriptor.product == p)
      return true;
  return false;
}

inline constexpr std::uint16_t max_notify_packet = 64; // the interrupt read buffer

// Endpoint sizes the driver can use: bulk endpoints of at least 8 bytes (the TX command
// words; a receive's packets), an interrupt endpoint of 4 (INT_STS) to 64 bytes.
constexpr bool usable(const function& fn) noexcept {
  return fn.bulk_in.max_packet >= 8 && fn.bulk_out.max_packet >= 8 && fn.notify.max_packet >= 4 &&
         fn.notify.max_packet <= max_notify_packet;
}

// The function in a configuration (read_configuration's bytes) of a device is_lan95xx
// accepts: the first interface with a bulk IN, a bulk OUT and an interrupt IN endpoint,
// of sizes usable() takes.
constexpr std::optional<function> find_function(std::span<const std::byte> config) noexcept {
  const auto head = usb::parse_configuration_header(config);
  if (!head || head->total_length > config.size())
    return std::nullopt;
  config = config.first(head->total_length);
  function found;
  found.configuration = head->value;
  usb::descriptor_walker w(config);
  bool in_iface = false, have_in = false, have_out = false, have_notify = false;
  while (const auto v = w.next()) {
    if (const auto i = usb::parse_interface(*v)) {
      if (in_iface && have_in && have_out && have_notify)
        break;
      in_iface = i->alternate == 0;
      found.interface = i->number;
      have_in = have_out = have_notify = false;
      continue;
    }
    if (!in_iface)
      continue;
    if (const auto e = usb::parse_endpoint(*v)) {
      if (e->type == usb::transfer_type::bulk && e->dir() == usb::direction::in && !have_in) {
        found.bulk_in = *e;
        have_in = true;
      } else if (e->type == usb::transfer_type::bulk && e->dir() == usb::direction::out &&
                 !have_out) {
        found.bulk_out = *e;
        have_out = true;
      } else if (e->type == usb::transfer_type::interrupt && e->dir() == usb::direction::in &&
                 !have_notify) {
        found.notify = *e;
        have_notify = true;
      }
    }
  }
  if (w.malformed() || !in_iface || !have_in || !have_out || !have_notify)
    return std::nullopt;
  if (!usable(found))
    return std::nullopt;
  return found;
}

// The function of enumerated device `dev` (its first configuration read into `scratch`):
// unsupported for a device is_lan95xx does not take, or a configuration without it; the
// read's errors. The function finder of usb::cdc::hub_path.
struct function_finder {
  using function_type = function;
  template <usb::host_controller H, io::timer_service T>
  static task<io::result<function>> find(H& host, T& timers, usb::device& dev, vtr::lease& scratch,
                                         io::cancel_token stop) {
    if (!is_lan95xx(dev.descriptor))
      co_return std::unexpected(io::error::unsupported);
    if (auto r = co_await usb::read_configuration(host, timers, dev, 0, scratch, stop); !r)
      co_return std::unexpected(r.error());
    const auto found = find_function(scratch.bytes());
    if (!found)
      co_return std::unexpected(io::error::unsupported);
    co_return *found;
  }
};

} // namespace vtr::lan95xx
