// usb: what a host reads from a CDC-ECM network function before it moves a frame. The
// configuration below is the one QEMU's usb-net offers as its second configuration; the
// example finds the ECM function in it, as cdc::ecm_device::start's caller does, and
// prints the requests start() then makes. Enumeration and the frames themselves run over
// a host controller (hal/dwc2 on the Raspberry Pi; usb/testing/sim_host.hpp in tests).
#include <array>
#include <cstdio>
#include <vtr/usb/cdc_ecm.hpp>

using namespace vtr;

int main() {
  constexpr std::array<std::uint8_t, 80> config{
      9,  2,    80,   0,    2,  2,  0, 0xc0, 0x32,             // configuration 2
      9,  4,    0,    0,    1,  2,  6, 0,    0,                // communications
      5,  0x24, 0,    0x10, 1,                                 // header
      5,  0x24, 6,    0,    1,                                 // union: 0 -> 1
      13, 0x24, 0x0f, 4,    0,  0,  0, 0,    0xea, 5, 0, 0, 0, // Ethernet, MAC str 4
      7,  5,    0x81, 3,    16, 0,  5,                         // notifications
      9,  4,    1,    0,    0,  10, 0, 0,    0,                // data, alternate 0
      9,  4,    1,    1,    2,  10, 0, 0,    0,                // data, alternate 1
      7,  5,    0x82, 2,    64, 0,  0,                         // bulk IN
      7,  5,    0x02, 2,    64, 0,  0};                        // bulk OUT
  const auto f = usb::cdc::find_ecm(std::as_bytes(std::span(config)));
  if (!f)
    return 1;
  std::printf("ECM function: configuration %u, control interface %u, data interface %u "
              "alternate %u, MAC in string %u, frames up to %u bytes\n",
              f->configuration, f->control_interface, f->data_interface, f->data_alternate,
              f->mac_string, f->max_segment);
  std::printf("bulk IN 0x%02x (%u-byte packets), bulk OUT 0x%02x, notifications 0x%02x\n",
              f->bulk_in.address, f->bulk_in.max_packet, f->bulk_out.address,
              f->notify ? f->notify->address : 0);
  const usb::setup_packet steps[] = {
      usb::set_configuration(f->configuration),
      usb::get_descriptor(usb::descriptor::string, 0, 255),
      usb::get_descriptor(usb::descriptor::string, f->mac_string, 255, usb::lang_en_us),
      usb::set_interface(f->data_interface, f->data_alternate)};
  for (const auto& s : steps)
    std::printf("  request %02x %02x value %04x index %04x length %u\n", s.request_type, s.request,
                s.value, s.index, s.length);
  return f->configuration == 2 && f->bulk_in.max_packet == 64 ? 0 : 1;
}
