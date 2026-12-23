// Fuzz target: everything a USB device returns that the host parses. The input is read as a
// configuration (the descriptor walk, every interface and endpoint, find_ecm, find_keyboard), a HID
// boot keyboard report, a device descriptor, a string descriptor (languages and the MAC string),
// and a CDC notification, a hub descriptor, a hub port status and a hub's status-change report.
// None may read past the input; what find_ecm returns must lie inside it.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/hub_watch.hpp>
#include <vtr/usb/usb.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::usb;
  const std::span<const std::byte> in(reinterpret_cast<const std::byte*>(data), size);
  descriptor_walker w(in);
  std::size_t walked = 0;
  while (const auto v = w.next()) {
    walked += v->bytes.size();
    if (v->bytes.size() < 2 || v->bytes.data() < in.data() ||
        v->bytes.data() + v->bytes.size() > in.data() + in.size())
      std::abort();
    (void)parse_interface(*v);
    if (const auto e = parse_endpoint(*v); e && (e->max_packet == 0 || e->number() == 0))
      std::abort();
  }
  if (walked > size)
    std::abort();
  if (const auto f = cdc::find_ecm(in)) {
    if (f->max_segment < 64 || f->max_segment > cdc::max_frame || f->mac_string == 0 ||
        f->bulk_in.dir() != direction::in || f->bulk_out.dir() != direction::out)
      std::abort();
  }
  if (const auto k = hid::find_keyboard(in);
      k && (k->in.dir() != direction::in || k->in.max_packet < 8))
    std::abort();
  if (const auto r = hid::parse_report(in)) {
    for (auto key : r->keys)
      (void)hid::to_ascii(key, r->modifiers);
  }
  (void)parse_configuration_header(in);
  if (const auto d = parse_device_descriptor(in);
      d && d->max_packet0 > 64 && (d->max_packet0 != 512 || d->usb_version < 0x0300))
    std::abort();
  (void)parse_first_language(in);
  if (const auto u = string_units(in); u && (u->size() % 2 != 0 || u->size() + 2 > size))
    std::abort();
  if (const auto m = parse_mac_string(in); m && m->is_multicast())
    std::abort();
  if (const auto n = cdc::parse_notification(in); n && n->length > size - 8)
    std::abort();
  if (const auto h = parse_hub_descriptor(in); h && (h->ports == 0 || h->ports > hub_max_ports))
    std::abort();
  (void)parse_port_status(in);
  if (const auto e = find_change_endpoint(in);
      e && (e->max_packet == 0 || e->max_packet > hub_change_packet || e->dir() != direction::in))
    std::abort();
  if (size > 0) { // a hub's status-change report: the first byte is its port count
    const auto ports = static_cast<std::uint8_t>(1 + data[0] % hub_max_ports);
    if (const auto c = parse_hub_changes(in.subspan(1), ports); c && (*c >> (ports + 1)) != 0)
      std::abort();
  }
  return 0;
}
