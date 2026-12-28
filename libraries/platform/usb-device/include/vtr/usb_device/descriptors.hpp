// What a device says of itself, as bytes that the compiler makes (USB 2.0, 9.6). For those who
// write a function for device.hpp:
//
//   constexpr auto about = usb_device::device_bytes(who, 0x02, 0x02, 0x00);
//   constexpr auto parts = usb_device::configuration<2>(
//       usb_device::interface_bytes({.number = 0, .endpoints = 1, .interface_class = 0x02}),
//       usb_device::endpoint_bytes(0x81, usb::transfer_type::interrupt, 16, 255), ...);
//
// A length or a count that does not fit does not compile. The host's side of the same bytes is
// vtr/usb/usb.hpp, whose parsers the tests hold against these.
//
// The numbers of a vendor and a product belong to somebody. `identity` has no default for them.
// test_vendor and test_product are pid.codes' 1209:0001, "reserved for use in private testing"; it
// "MUST NOT be used on any device that will be redistributed, sold, or manufactured"
// (https://pid.codes/1209/0001/). Whoever gives a device away needs a number of their own: from
// USB-IF, or from somebody who may give one out.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/controller.hpp>

namespace vtr::usb_device {

inline constexpr std::uint16_t test_vendor = 0x1209, test_product = 0x0001;

// Who made the device, and what it is: what a computer shows of it. The texts are ASCII, of 126
// characters at most, and outlive the device; null for none.
struct identity {
  std::uint16_t vendor, product;
  std::uint16_t version = 0x0100; // 1.00, in decimal digits
  const char* maker = nullptr;
  const char* name = nullptr;
  const char* serial = nullptr; // another one for each device, or null
};

// The numbers of the texts in a device descriptor. String 0 is the list of languages.
inline constexpr std::uint8_t maker_text = 1, name_text = 2, serial_text = 3;

namespace detail {
void this_configuration_is_too_long(); // not constexpr: the call is the error
template <class... B>
constexpr auto bytes_of(B... value) noexcept {
  return std::array<std::byte, sizeof...(B)>{static_cast<std::byte>(value)...};
}
constexpr unsigned low(std::uint16_t value) noexcept { return value & 0xffu; }
constexpr unsigned high(std::uint16_t value) noexcept { return value >> 8; }
} // namespace detail

// The device descriptor (table 9-8) of a USB 2.0 device with one configuration.
constexpr auto device_bytes(const identity& who, std::uint8_t device_class,
                            std::uint8_t device_subclass, std::uint8_t device_protocol) noexcept {
  using detail::high, detail::low;
  return detail::bytes_of(
      usb::device_descriptor_size, usb::descriptor::device, 0x00, 0x02, device_class,
      device_subclass, device_protocol, packet_bytes, low(who.vendor), high(who.vendor),
      low(who.product), high(who.product), low(who.version), high(who.version),
      who.maker != nullptr ? maker_text : 0, who.name != nullptr ? name_text : 0,
      who.serial != nullptr ? serial_text : 0, 1);
}

// An interface descriptor (table 9-12), without alternate settings.
constexpr auto interface_bytes(const usb::interface_descriptor& of) noexcept {
  return detail::bytes_of(9, usb::descriptor::interface, of.number, of.alternate, of.endpoints,
                          of.interface_class, of.interface_subclass, of.interface_protocol,
                          of.name);
}

// An endpoint descriptor (table 9-13). `interval_ms` is for interrupt endpoints.
constexpr auto endpoint_bytes(std::uint8_t address, usb::transfer_type type,
                              std::uint16_t max_packet, std::uint8_t interval_ms) noexcept {
  return detail::bytes_of(7, usb::descriptor::endpoint, address, static_cast<std::uint8_t>(type),
                          detail::low(max_packet), detail::high(max_packet), interval_ms);
}

// The configuration (table 9-10) with value 1, that takes its power from the cable, `milliamperes`
// at most, and what is in it.
template <std::uint8_t Interfaces, std::size_t... Sizes>
consteval auto configuration(unsigned milliamperes, const std::array<std::byte, Sizes>&... parts) {
  constexpr std::size_t size = (usb::configuration_header_size + ... + Sizes);
  if (size > 0xffff || milliamperes > 500)
    detail::this_configuration_is_too_long();
  std::array<std::byte, size> all{};
  std::size_t at = 0;
  const auto add = [&](const auto& part) {
    for (const std::byte b : part)
      all[at++] = b;
  };
  add(detail::bytes_of(usb::configuration_header_size, usb::descriptor::configuration, size & 0xff,
                       size >> 8, Interfaces, 1, 0, 0x80, (milliamperes + 1) / 2));
  (add(parts), ...);
  return all;
}

} // namespace vtr::usb_device
