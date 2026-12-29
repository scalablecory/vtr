// A serial device on a wire with a host that a test moves, and what a computer's terminal does with
// it: for the tests of device.hpp and serial.hpp.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace usb_device_tests {

using namespace vtr::usb_device::testing;
namespace usb = vtr::usb;

// The name has 31 characters: as a descriptor it is one full packet.
inline constexpr vtr::usb_device::identity who{
    .vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "a device for tests, thirty-one."};

struct bench {
  plain_controller chip{};
  wire cable{chip};
  wire_clock clock{cable};
  vtr::usb_device::serial<256> text{who, clock};
  vtr::usb_device::device<plain_controller, vtr::usb_device::serial<256>> device{chip, text};
  bool stuck = false;           // the program does not come to poll()
  std::function<void()> also{}; // what else the program does then
  hand_host host{cable, [this] {
                   if (stuck)
                     return;
                   device.poll();
                   if (also)
                     also();
                 }};

  // PSTN 1.2, 6.3.12: bit 0 is DTR.
  ending dtr(bool on) {
    return host
        .control({.request_type = 0x21,
                  .request = 0x22,
                  .value = static_cast<std::uint16_t>(on ? 3 : 0),
                  .index = 0,
                  .length = 0})
        .end;
  }
  // The text of one IN token, if any.
  std::string take_one() {
    std::string got;
    const outcome one = host.in(2);
    if (one.what == answer::data)
      for (const std::byte b : one.data.view())
        got.push_back(static_cast<char>(b));
    return got;
  }
  // What a program that reads gets within some milliseconds. An IN token comes every 50 us.
  std::string read(unsigned ms) {
    std::string got;
    const std::uint64_t end = cable.now() + ms * ticks_per_ms;
    while (cable.now() < end) {
      got += take_one();
      host.idle(50 * ticks_per_us);
    }
    return got;
  }
  // As Linux opens a port: it sets DTR, then reads.
  std::string open_and_read(unsigned ms) {
    if (dtr(true) != ending::done)
      return "DTR was refused";
    return read(ms);
  }
  // OUT packets that the device took, repeated ones not.
  [[nodiscard]] unsigned received() const { return chip.received; }
  bool plug_in() {
    device.connect();
    return host.meet();
  }
  // What the host blames the device for, and calls that no driver could follow. Empty when good.
  [[nodiscard]] std::string wrong() const {
    std::string all;
    for (const std::string& fault : host.faults)
      all += fault + "; ";
    if (chip.misuses != 0)
      all += std::to_string(chip.misuses) + " misuses of the controller";
    return all;
  }
};

} // namespace usb_device_tests
