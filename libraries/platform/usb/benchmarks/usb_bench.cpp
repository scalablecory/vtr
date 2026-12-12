// The per-packet and per-device costs of the USB core: the transfer queue's bookkeeping
// (submit, start, finish, deliver: once per transfer, so once per frame on CDC-ECM), and
// the descriptor parsing done once per device.
#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/controller.hpp>

using namespace vtr;

namespace {
constexpr std::array<std::uint8_t, 80> ecm_config{
    9, 2,    80, 0,    2,    2,  0, 0xc0, 0x32, 9,    4,    0, 0, 1,  2, 6,    0,    0,  5, 0x24,
    0, 0x10, 1,  5,    0x24, 6,  0, 1,    13,   0x24, 0x0f, 4, 0, 0,  0, 0,    0xea, 5,  0, 0,
    0, 7,    5,  0x81, 3,    16, 0, 5,    9,    4,    1,    0, 0, 10, 0, 0,    0,    9,  4, 1,
    1, 2,    10, 0,    0,    0,  7, 5,    0x82, 2,    64,   0, 0, 7,  5, 0x02, 2,    64, 0, 0};
std::uint64_t completed = 0;
void count(usb::transfer&) noexcept { ++completed; }
} // namespace

BENCHMARK("usb: transfer queue submit, start, finish, deliver", n) {
  usb::transfer_queue q;
  usb::pipe p{1, 2, usb::direction::out, usb::transfer_type::bulk, 64};
  usb::transfer t;
  t.p = &p;
  t.on_complete = &count;
  for (std::uint64_t i = 0; i < n; ++i) {
    q.submit(t);
    usb::transfer* s = q.next();
    bench::do_not_optimize(s);
    q.finish(*s, std::size_t{1514});
    q.deliver();
  }
  bench::do_not_optimize(completed);
}

BENCHMARK("usb: find_ecm in usb-net's configuration", n) {
  const auto in = std::as_bytes(std::span(ecm_config));
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(in);
    auto f = usb::cdc::find_ecm(in);
    bench::do_not_optimize(f);
  }
}

BENCHMARK("usb: parse a NETWORK_CONNECTION notification", n) {
  constexpr std::array<std::uint8_t, 8> note{0xa1, 0, 1, 0, 0, 0, 0, 0};
  const auto in = std::as_bytes(std::span(note));
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(in);
    auto m = usb::cdc::parse_notification(in);
    bench::do_not_optimize(m);
  }
}

VTR_BENCH_MAIN
