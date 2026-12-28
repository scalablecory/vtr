// usb-device's templates, compiled for each freestanding target, 32-bit ones among them, over a
// controller that nothing is plugged into.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/serial.hpp>

namespace {

using vtr::usb_device::event;

struct no_cable {
  void connect(bool) noexcept {}
  void set_address(std::uint8_t) noexcept {}
  void open(std::uint8_t, vtr::usb::transfer_type) noexcept {}
  void close() noexcept {}
  void send(std::uint8_t, std::span<const std::byte>) noexcept {}
  void receive(std::uint8_t) noexcept {}
  void read(std::uint8_t, std::span<std::byte>) noexcept {}
  void stall(std::uint8_t) noexcept {}
  void unstall(std::uint8_t) noexcept {}
  bool revoke(std::uint8_t) noexcept { return true; }
  void watch_frames(bool) noexcept {}
  event next_event() noexcept { return next; }
  event next{};
};

struct still_clock {
  [[nodiscard]] vtr::time::instant now() const noexcept { return {}; }
};

} // namespace

extern "C" bool vtr_freestanding_usb_device(const char* text, std::size_t size) {
  static still_clock clock;
  static no_cable cable;
  static vtr::usb_device::serial<> serial(
      {.vendor = vtr::usb_device::test_vendor, .product = vtr::usb_device::test_product}, clock);
  static vtr::usb_device::device device(cable, serial);
  device.connect();
  serial.add(std::string_view(text, size));
  return device.poll();
}
