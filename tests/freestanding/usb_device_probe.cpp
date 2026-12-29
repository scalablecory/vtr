// usb-device's templates, compiled for each freestanding target, 32-bit ones among them, over a
// controller that nothing is plugged into.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/typing.hpp>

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

namespace {

vtr::task<void> read_all(vtr::usb_device::typing& keys, vtr::io::cancel_token stop,
                         std::size_t& out) {
  const auto line = co_await keys.read_line();
  const char key = co_await keys.read();
  const auto maybe_line = co_await keys.read_line(stop);
  const auto maybe_key = co_await keys.read(stop);
  out = line.size() + (key != '\n' && maybe_line && maybe_key ? maybe_line->size() : 0);
}

} // namespace

extern "C" bool vtr_freestanding_usb_typing(std::size_t* read) {
  static still_clock clock;
  static no_cable cable;
  static vtr::usb_device::serial<> serial(
      {.vendor = vtr::usb_device::test_vendor, .product = vtr::usb_device::test_product}, clock);
  static vtr::usb_device::device device(cable, serial);
  static vtr::usb_device::typing keys;
  static vtr::io::cancel_source stop;
  static vtr::task<void> reader = read_all(keys, stop.token(), *read);
  reader.handle().resume();
  device.poll();
  if (keys.serve(serial, cable))
    device.poll();
  return keys.resume();
}
