// CDC Ethernet Control Model's descriptors and notifications (USB CDC 1.2 and its ECM
// subclass 1.2): the class, subclass and request codes, find_ecm() over a configuration's
// descriptors and parse_notification() over the interrupt endpoint's data. What the device
// sends is untrusted: both refuse what does not parse (fuzzed by usb's descriptor fuzzer).
// cdc_ecm.hpp's ecm_device uses them.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/usb/usb.hpp>

namespace vtr::usb::cdc {

inline constexpr std::uint8_t class_communications = 0x02, subclass_ethernet = 0x06,
                              class_data = 0x0a;
inline constexpr std::uint8_t subtype_header = 0x00, subtype_union = 0x06, subtype_ethernet = 0x0f;
inline constexpr std::uint8_t request_set_ethernet_packet_filter = 0x43;
// SET_ETHERNET_PACKET_FILTER bits (ECM 6.2.4).
inline constexpr std::uint16_t filter_promiscuous = 1u << 0, filter_all_multicast = 1u << 1,
                               filter_directed = 1u << 2, filter_broadcast = 1u << 3,
                               filter_multicast = 1u << 4;
inline constexpr std::uint8_t notify_network_connection = 0x00,
                              notify_connection_speed_change = 0x2a;
inline constexpr std::uint16_t ethernet_header = 14;
// The longest frame this driver delivers or sends (no FCS; no VLAN tag).
inline constexpr std::uint16_t max_frame = 1514;

// What find_ecm found.
struct ecm_function {
  std::uint8_t configuration = 0; // bConfigurationValue
  std::uint8_t control_interface = 0;
  std::uint8_t data_interface = 0;
  std::uint8_t data_alternate = 0;
  std::uint8_t mac_string = 0;   // iMACAddress
  std::uint16_t max_segment = 0; // wMaxSegmentSize, at most max_frame
  endpoint_descriptor bulk_in{}, bulk_out{};
  std::optional<endpoint_descriptor> notify{}; // interrupt IN on the control interface
};

// The ECM function of a configuration (read_configuration's bytes), or nothing if it has
// none, or its descriptors are malformed, or it lacks the Union or Ethernet descriptor or
// a data alternate setting with both bulk endpoints. wMaxSegmentSize below 64 is refused;
// above max_frame it is taken as max_frame (this driver's limit).
constexpr std::optional<ecm_function> find_ecm(std::span<const std::byte> config) noexcept {
  const auto head = parse_configuration_header(config);
  if (!head || head->total_length > config.size())
    return std::nullopt;
  config = config.first(head->total_length);
  ecm_function found;
  found.configuration = head->value;
  // Pass 1: the communications interface, its functional descriptors and its endpoint.
  bool in_control = false, have_control = false, have_union = false, have_ether = false;
  {
    descriptor_walker w(config);
    while (const auto v = w.next()) {
      if (const auto i = parse_interface(*v)) {
        if (have_control && in_control)
          break; // the first ECM interface only
        in_control = i->interface_class == class_communications &&
                     i->interface_subclass == subclass_ethernet && i->alternate == 0;
        if (in_control) {
          have_control = true;
          found.control_interface = i->number;
        }
        continue;
      }
      if (!in_control)
        continue;
      if (v->type == descriptor::cs_interface && v->bytes.size() >= 3) {
        const std::uint8_t sub = detail::u8(v->bytes, 2);
        if (sub == subtype_union && v->bytes.size() >= 5 && !have_union) {
          if (detail::u8(v->bytes, 3) != found.control_interface)
            return std::nullopt; // the master is the communications interface (CDC 5.2.3.2)
          found.data_interface = detail::u8(v->bytes, 4);
          have_union = true;
        } else if (sub == subtype_ethernet && v->bytes.size() >= 13 && !have_ether) {
          found.mac_string = detail::u8(v->bytes, 3);
          found.max_segment = detail::u16(v->bytes, 8);
          have_ether = true;
        }
      } else if (const auto e = parse_endpoint(*v)) {
        if (e->type == transfer_type::interrupt && e->dir() == direction::in && !found.notify)
          found.notify = *e;
      }
    }
    if (w.malformed() || !have_control || !have_union || !have_ether || found.mac_string == 0 ||
        found.max_segment < 64)
      return std::nullopt;
    if (found.max_segment > max_frame)
      found.max_segment = max_frame;
  }
  // Pass 2: the data interface's alternate setting with a bulk IN and a bulk OUT.
  descriptor_walker w(config);
  bool in_data = false, have_in = false, have_out = false;
  std::uint8_t alt = 0;
  while (const auto v = w.next()) {
    if (const auto i = parse_interface(*v)) {
      if (in_data && have_in && have_out)
        break;
      in_data = i->number == found.data_interface && i->interface_class == class_data;
      alt = i->alternate;
      have_in = have_out = false;
      continue;
    }
    if (!in_data)
      continue;
    if (const auto e = parse_endpoint(*v); e && e->type == transfer_type::bulk) {
      if (e->dir() == direction::in && !have_in) {
        found.bulk_in = *e;
        have_in = true;
      } else if (e->dir() == direction::out && !have_out) {
        found.bulk_out = *e;
        have_out = true;
      }
    }
  }
  if (w.malformed() || !in_data || !have_in || !have_out)
    return std::nullopt;
  found.data_alternate = alt;
  return found;
}

// A notification on the interrupt endpoint (CDC 6.3): the header, and for
// NETWORK_CONNECTION the state. Nothing for fewer than 8 bytes, a header that is not a
// class notification to an interface (bmRequestType 0xA1), or a wLength past the bytes.
struct notification {
  std::uint8_t code = 0;
  std::uint16_t value = 0, index = 0, length = 0;
};
constexpr std::optional<notification>
parse_notification(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < 8 || detail::u8(bytes, 0) != 0xa1)
    return std::nullopt;
  notification n{detail::u8(bytes, 1), detail::u16(bytes, 2), detail::u16(bytes, 4),
                 detail::u16(bytes, 6)};
  if (n.length > bytes.size() - 8)
    return std::nullopt;
  return n;
}

} // namespace vtr::usb::cdc
