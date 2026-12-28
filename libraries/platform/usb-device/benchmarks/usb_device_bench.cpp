// usb_device::serial: a line from add() to a controller that has a reader, and a line that nobody
// reads, which drops an older one.
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/serial.hpp>

namespace {

using vtr::usb_device::event;
using vtr::usb_device::happened;

constexpr std::string_view line = "the lamp is on, 21.5 C\n"; // 24 characters on the cable

struct hand_clock {
  vtr::time::instant at{};
  [[nodiscard]] vtr::time::instant now() const noexcept { return at; }
};

// A computer that has met the device, and takes each packet at once when it `reads`.
struct quick_controller {
  event next{.what = happened::reset};
  bool reads = false;
  std::uint64_t bytes = 0;

  void connect(bool) noexcept {}
  void set_address(std::uint8_t) noexcept {}
  void open(std::uint8_t, vtr::usb::transfer_type) noexcept {}
  void close() noexcept {}
  void send(std::uint8_t endpoint, std::span<const std::byte> packet) noexcept {
    if (endpoint != 0x82 || !reads)
      return;
    bytes += packet.size();
    next = {.what = happened::sent, .endpoint = endpoint};
  }
  void receive(std::uint8_t) noexcept {}
  void read(std::uint8_t, std::span<std::byte>) noexcept {}
  void stall(std::uint8_t) noexcept {}
  void unstall(std::uint8_t) noexcept {}
  bool revoke(std::uint8_t) noexcept { return true; }
  void watch_frames(bool) noexcept {}
  event next_event() noexcept {
    const event now = next;
    next = {};
    return now;
  }
};

struct bench {
  hand_clock clock{};
  quick_controller cable{};
  vtr::usb_device::serial<> text{{.vendor = 0x1209, .product = 0x0001}, clock};
  vtr::usb_device::device<quick_controller, vtr::usb_device::serial<>> device{cable, text};

  explicit bench(bool reads) {
    cable.reads = reads;
    device.poll();
    for (const auto& request : {vtr::usb::set_address(5), vtr::usb::set_configuration(1)}) {
      cable.next = {.what = happened::setup, .setup = request};
      device.poll();
    }
    device.poll(); // the empty packet was taken: the reader's pause begins
    clock.at += vtr::time::seconds(1);
    device.poll();
    if (text.heard() != reads)
      vtr::panic("the reader is not as the case says");
  }
};

} // namespace

BENCHMARK("usb_device: a line of 24 characters to a reader", n) {
  bench b(true);
  for (std::uint64_t i = 0; i < n; ++i) {
    b.text.add(line);
    b.device.poll();
  }
  if (b.cable.bytes != n * (line.size() + 1))
    vtr::panic("a line is missing");
}

BENCHMARK("usb_device: a line of 24 characters that nobody reads", n) {
  bench b(false);
  for (std::uint64_t i = 0; i < n; ++i)
    b.text.add(line);
  if (b.text.empty())
    vtr::panic("nothing was kept");
}

VTR_BENCH_MAIN
