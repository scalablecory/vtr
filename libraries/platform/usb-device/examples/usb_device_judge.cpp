// A driver of a USB controller before a computer that judges it, over a cable that loses one packet
// in each round. Here the driver is the library's plain one; put yours in its place.
#include <cstdio>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace usb_device = vtr::usb_device;
namespace testing = vtr::usb_device::testing;

// guide: round
// The computer meets the device, and packet exchange number `lost` goes wrong.
bool round(std::uint64_t lost) {
  testing::plain_controller controller; // your driver, over a model of its chip
  testing::wire cable(controller);
  testing::wire_clock clock(cable);
  usb_device::serial<> text({.vendor = usb_device::test_vendor,
                             .product = usb_device::test_product,
                             .maker = "me",
                             .name = "my lamp"},
                            clock);
  usb_device::device device(controller, text);
  device.connect();

  testing::hand_host computer(cable, [&] { device.poll(); });
  computer.spoil_at = lost;
  computer.spoil_with = testing::mishap::data_damaged;
  const bool met = computer.meet();
  for (const std::string& what : computer.faults)
    std::printf("exchange %llu: %s\n", static_cast<unsigned long long>(lost), what.c_str());
  return met && computer.faults.empty();
}
// guide: end

int main() {
  unsigned good = 0;
  for (std::uint64_t lost = 0; lost < 20; ++lost)
    good += round(lost) ? 1 : 0;
  std::printf("%u of 20 rounds were good\n", good);
  return good == 20 ? 0 : 1;
}
