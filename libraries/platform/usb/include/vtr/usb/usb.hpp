// USB 2.0 framework types (USB 2.0 chapter 9): setup packets and the standard requests,
// and parsers for the device, configuration, interface, endpoint and string descriptors.
// Everything a device returns is untrusted: each parser checks lengths and types and
// returns nothing for a descriptor it cannot use; the configuration walker stops at the
// first descriptor whose length is short or runs past the buffer, and says so.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/io/address.hpp>

namespace vtr::usb {

// `super`: a USB 3 device (5 Gb/s and up) on a USB 3 port (xHCI; DWC2 never reports it).
enum class speed : std::uint8_t { low, full, high, super };
enum class transfer_type : std::uint8_t { control = 0, isochronous = 1, bulk = 2, interrupt = 3 };
enum class direction : std::uint8_t { out = 0, in = 1 };

// Standard request codes (USB 2.0 table 9-4) and descriptor types (table 9-5, and the
// class-specific ones the class drivers here read).
namespace request {
inline constexpr std::uint8_t get_status = 0, clear_feature = 1, set_feature = 3, set_address = 5,
                              get_descriptor = 6, get_configuration = 8, set_configuration = 9,
                              set_interface = 11;
}
namespace descriptor {
inline constexpr std::uint8_t device = 1, configuration = 2, string = 3, interface = 4,
                              endpoint = 5, cs_interface = 0x24, hub = 0x29;
}
// bmRequestType (table 9-2): direction, type and recipient.
namespace request_type {
inline constexpr std::uint8_t in = 0x80, standard = 0x00, class_ = 0x20, vendor = 0x40,
                              to_device = 0, to_interface = 1, to_endpoint = 2, to_other = 3;
}
inline constexpr std::uint16_t feature_endpoint_halt = 0;
inline constexpr std::uint16_t lang_en_us = 0x0409;
inline constexpr std::uint8_t max_address = 127;

// The eight bytes of a SETUP stage (USB 2.0 9.3), little-endian on the wire.
struct setup_packet {
  std::uint8_t request_type = 0;
  std::uint8_t request = 0;
  std::uint16_t value = 0;
  std::uint16_t index = 0;
  std::uint16_t length = 0; // bytes of the data stage

  [[nodiscard]] constexpr bool in() const noexcept {
    return (request_type & request_type::in) != 0;
  }
  constexpr void encode(std::span<std::byte, 8> out) const noexcept {
    out[0] = std::byte{request_type};
    out[1] = std::byte{request};
    out[2] = static_cast<std::byte>(value & 0xff);
    out[3] = static_cast<std::byte>(value >> 8);
    out[4] = static_cast<std::byte>(index & 0xff);
    out[5] = static_cast<std::byte>(index >> 8);
    out[6] = static_cast<std::byte>(length & 0xff);
    out[7] = static_cast<std::byte>(length >> 8);
  }
  static constexpr setup_packet decode(std::span<const std::byte, 8> in) noexcept {
    const auto u16 = [&](int i) {
      return static_cast<std::uint16_t>(std::to_integer<unsigned>(in[i]) |
                                        (std::to_integer<unsigned>(in[i + 1]) << 8));
    };
    return {std::to_integer<std::uint8_t>(in[0]), std::to_integer<std::uint8_t>(in[1]), u16(2),
            u16(4), u16(6)};
  }
  friend constexpr bool operator==(const setup_packet&, const setup_packet&) = default;
};

// The standard requests (USB 2.0 9.4).
constexpr setup_packet get_descriptor(std::uint8_t type, std::uint8_t index, std::uint16_t length,
                                      std::uint16_t language = 0) noexcept {
  return {request_type::in, request::get_descriptor,
          static_cast<std::uint16_t>((type << 8) | index), language, length};
}
constexpr setup_packet set_address(std::uint8_t address) noexcept {
  return {request_type::to_device, request::set_address, address, 0, 0};
}
constexpr setup_packet set_configuration(std::uint8_t value) noexcept {
  return {request_type::to_device, request::set_configuration, value, 0, 0};
}
constexpr setup_packet set_interface(std::uint8_t interface, std::uint8_t alternate) noexcept {
  return {request_type::to_interface, request::set_interface, alternate, interface, 0};
}
constexpr setup_packet clear_halt(std::uint8_t endpoint_address) noexcept {
  return {request_type::to_endpoint, request::clear_feature, feature_endpoint_halt,
          endpoint_address, 0};
}

namespace detail {
constexpr std::uint8_t u8(std::span<const std::byte> s, std::size_t i) noexcept {
  return std::to_integer<std::uint8_t>(s[i]);
}
constexpr std::uint16_t u16(std::span<const std::byte> s, std::size_t i) noexcept {
  return static_cast<std::uint16_t>(u8(s, i) | (u8(s, i + 1) << 8));
}
} // namespace detail

// The device descriptor (table 9-8).
struct device_descriptor {
  std::uint16_t usb_version = 0; // bcdUSB
  std::uint8_t device_class = 0, device_subclass = 0, device_protocol = 0;
  std::uint16_t max_packet0 = 0; // in bytes (512 for a USB 3 device's 09h)
  std::uint16_t vendor = 0, product = 0, device_version = 0;
  std::uint8_t manufacturer = 0, product_string = 0, serial = 0;
  std::uint8_t configurations = 0;
};
inline constexpr std::size_t device_descriptor_size = 18;

// The control endpoint's packet size from the first eight bytes of a device descriptor:
// bMaxPacketSize0 of 8, 16, 32 or 64 (USB 2.0 9.6.1), or 512 for the 09h (2^9) of a
// device whose bcdUSB is 3.0 or later, as one running at super speed reports itself
// (USB 3.2 9.6.1; at high speed such a device says 2.1 and 64). Nothing otherwise, or if
// the header is not a device descriptor's.
constexpr std::optional<std::uint16_t> parse_max_packet0(std::span<const std::byte> s) noexcept {
  if (s.size() < 8 || detail::u8(s, 0) < device_descriptor_size ||
      detail::u8(s, 1) != descriptor::device)
    return std::nullopt;
  const std::uint8_t m = detail::u8(s, 7);
  if (m == 9 && detail::u16(s, 2) >= 0x0300)
    return std::uint16_t{512};
  if (m != 8 && m != 16 && m != 32 && m != 64)
    return std::nullopt;
  return m;
}

constexpr std::optional<device_descriptor>
parse_device_descriptor(std::span<const std::byte> s) noexcept {
  if (s.size() < device_descriptor_size || !parse_max_packet0(s) || detail::u8(s, 17) == 0)
    return std::nullopt;
  device_descriptor d;
  d.usb_version = detail::u16(s, 2);
  d.device_class = detail::u8(s, 4);
  d.device_subclass = detail::u8(s, 5);
  d.device_protocol = detail::u8(s, 6);
  d.max_packet0 = *parse_max_packet0(s);
  d.vendor = detail::u16(s, 8);
  d.product = detail::u16(s, 10);
  d.device_version = detail::u16(s, 12);
  d.manufacturer = detail::u8(s, 14);
  d.product_string = detail::u8(s, 15);
  d.serial = detail::u8(s, 16);
  d.configurations = detail::u8(s, 17);
  return d;
}

// The configuration descriptor's header (table 9-10).
struct configuration_header {
  std::uint16_t total_length = 0;
  std::uint8_t interfaces = 0;
  std::uint8_t value = 0; // bConfigurationValue, for SET_CONFIGURATION
  std::uint8_t attributes = 0;
  std::uint8_t max_power = 0; // in 2 mA units
};
inline constexpr std::size_t configuration_header_size = 9;

constexpr std::optional<configuration_header>
parse_configuration_header(std::span<const std::byte> s) noexcept {
  if (s.size() < configuration_header_size || detail::u8(s, 0) < configuration_header_size ||
      detail::u8(s, 1) != descriptor::configuration)
    return std::nullopt;
  configuration_header h;
  h.total_length = detail::u16(s, 2);
  h.interfaces = detail::u8(s, 4);
  h.value = detail::u8(s, 5);
  h.attributes = detail::u8(s, 6);
  h.max_power = detail::u8(s, 8);
  if (h.total_length < configuration_header_size)
    return std::nullopt;
  return h;
}

struct interface_descriptor {
  std::uint8_t number = 0, alternate = 0, endpoints = 0;
  std::uint8_t interface_class = 0, interface_subclass = 0, interface_protocol = 0;
  std::uint8_t name = 0; // iInterface
};
struct endpoint_descriptor {
  std::uint8_t address = 0; // bEndpointAddress: number in bits 3..0, IN in bit 7
  transfer_type type = transfer_type::control;
  std::uint16_t max_packet = 0; // bits 10..0 of wMaxPacketSize
  std::uint8_t interval = 0;
  [[nodiscard]] constexpr std::uint8_t number() const noexcept { return address & 0x0f; }
  [[nodiscard]] constexpr usb::direction dir() const noexcept {
    return (address & 0x80) != 0 ? direction::in : direction::out;
  }
};

// One descriptor inside a configuration: its type and its bytes (header included).
struct descriptor_view {
  std::uint8_t type = 0;
  std::span<const std::byte> bytes{};
};

// Walks the descriptors of a configuration (the bytes GET_DESCRIPTOR(configuration)
// returned, header first). next() returns each in turn, then nothing; it also returns
// nothing at a descriptor whose bLength is below 2 or runs past the end, and then
// malformed() is true: what follows cannot be found.
class descriptor_walker {
public:
  constexpr explicit descriptor_walker(std::span<const std::byte> config) noexcept : s_(config) {}
  constexpr std::optional<descriptor_view> next() noexcept {
    if (at_ >= s_.size() || bad_)
      return std::nullopt;
    if (s_.size() - at_ < 2) {
      bad_ = true;
      return std::nullopt;
    }
    const std::size_t len = detail::u8(s_, at_);
    if (len < 2 || len > s_.size() - at_) {
      bad_ = true;
      return std::nullopt;
    }
    descriptor_view v{detail::u8(s_, at_ + 1), s_.subspan(at_, len)};
    at_ += len;
    return v;
  }
  [[nodiscard]] constexpr bool malformed() const noexcept { return bad_; }

private:
  std::span<const std::byte> s_;
  std::size_t at_ = 0;
  bool bad_ = false;
};

constexpr std::optional<interface_descriptor> parse_interface(const descriptor_view& v) noexcept {
  if (v.type != descriptor::interface || v.bytes.size() < 9)
    return std::nullopt;
  interface_descriptor d;
  d.number = detail::u8(v.bytes, 2);
  d.alternate = detail::u8(v.bytes, 3);
  d.endpoints = detail::u8(v.bytes, 4);
  d.interface_class = detail::u8(v.bytes, 5);
  d.interface_subclass = detail::u8(v.bytes, 6);
  d.interface_protocol = detail::u8(v.bytes, 7);
  d.name = detail::u8(v.bytes, 8);
  return d;
}
// An endpoint descriptor (table 9-13). Nothing for endpoint 0 (never described), a
// maximum packet size of 0, or an isochronous endpoint (no driver here uses one).
constexpr std::optional<endpoint_descriptor> parse_endpoint(const descriptor_view& v) noexcept {
  if (v.type != descriptor::endpoint || v.bytes.size() < 7)
    return std::nullopt;
  endpoint_descriptor d;
  d.address = detail::u8(v.bytes, 2);
  d.type = static_cast<transfer_type>(detail::u8(v.bytes, 3) & 3);
  d.max_packet = static_cast<std::uint16_t>(detail::u16(v.bytes, 4) & 0x7ff);
  d.interval = detail::u8(v.bytes, 6);
  if ((d.address & 0x70) != 0 || d.number() == 0 || d.max_packet == 0 ||
      d.type == transfer_type::isochronous || d.type == transfer_type::control)
    return std::nullopt;
  return d;
}

// String descriptors (9.6.7): the first language ID of string 0, and a string's UTF-16LE
// code units.
constexpr std::optional<std::uint16_t> parse_first_language(std::span<const std::byte> s) noexcept {
  if (s.size() < 4 || detail::u8(s, 0) < 4 || detail::u8(s, 1) != descriptor::string)
    return std::nullopt;
  return detail::u16(s, 2);
}
// The code units of a string descriptor (bLength bounded by the bytes received; an odd
// length drops its last byte). Nothing if the header is not a string descriptor's.
constexpr std::optional<std::span<const std::byte>>
string_units(std::span<const std::byte> s) noexcept {
  if (s.size() < 2 || detail::u8(s, 1) != descriptor::string || detail::u8(s, 0) < 2)
    return std::nullopt;
  std::size_t len = detail::u8(s, 0);
  if (len > s.size())
    return std::nullopt;
  len = 2 + ((len - 2) & ~std::size_t{1});
  return s.subspan(2, len - 2);
}

// A MAC address written as twelve hexadecimal digits in a string descriptor (the CDC
// Ethernet iMACAddress, CDC ECM 1.2 5.4: "the 48 bit Ethernet MAC address ... in
// hexadecimal", most significant first). Upper or lower case; any other character, a
// length other than 12, or a multicast address is refused.
constexpr std::optional<io::mac_address> parse_mac_string(std::span<const std::byte> s) noexcept {
  const auto units = string_units(s);
  if (!units || units->size() != 24)
    return std::nullopt;
  io::mac_address m{};
  for (std::size_t i = 0; i < 12; ++i) {
    const std::uint16_t c = detail::u16(*units, 2 * i);
    unsigned v = 0;
    if (c >= '0' && c <= '9')
      v = c - '0';
    else if (c >= 'a' && c <= 'f')
      v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      v = c - 'A' + 10;
    else
      return std::nullopt;
    m.bytes[i / 2] = static_cast<std::uint8_t>((m.bytes[i / 2] << 4) | v);
  }
  if (m.is_multicast() || m == io::mac_address{})
    return std::nullopt;
  return m;
}

} // namespace vtr::usb
