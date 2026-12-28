// A lamp that is a serial port to a computer, with both of them simulated: it talks before anybody
// reads, and a terminal that is opened later shows it all.
#include <cstdio>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace usb_device = vtr::usb_device;
namespace testing = vtr::usb_device::testing;

int main() {
  testing::plain_controller controller; // on a board, the driver of its controller
  testing::wire cable(controller);
  testing::wire_clock clock(cable);

  // The device: text over a controller.
  usb_device::serial<> text({.vendor = usb_device::test_vendor,
                             .product = usb_device::test_product,
                             .maker = "me",
                             .name = "my lamp"},
                            clock);
  usb_device::device device(controller, text);
  device.connect();
  text.add("the lamp is on\n");

  // The computer: it meets the device, and later a terminal opens the port and reads.
  testing::hand_host computer(cable, [&] { device.poll(); });
  std::printf("the computer knows it: %s\n", computer.meet() ? "yes" : "no");
  text.add("the lamp is off\n");
  for (unsigned ms = 0; ms < 200; ++ms) {
    const testing::outcome packet = computer.in(2);
    if (packet.what == testing::answer::data)
      for (const std::byte b : packet.data.view())
        if (b != std::byte{'\r'})
          std::putchar(std::to_integer<int>(b));
    computer.idle(testing::ticks_per_ms);
  }
}
