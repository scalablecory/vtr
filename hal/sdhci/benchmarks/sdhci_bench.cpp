// The driver's cost per request over the register model: a 4 KiB read (CMD18, eight
// blocks through the buffer data port, CMD12) and a status command (CMD13). The model's
// own stepping is part of the time: a ceiling for the driver, not a board's number.
#include <vtr/bench/bench.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>

using namespace vtr;

namespace {
using drv_t = sdhci::host<sdhci::testing::sim_sdhci<>::space::bus_type>;
struct waiter : sd::request {
  bool done = false;
};
void mark(sd::request& r) noexcept { static_cast<waiter&>(r).done = true; }

struct still_clock { // nothing waits on the inhibit here
  time::instant now() const noexcept { return {}; }
};

struct rig {
  sd::testing::sim_card card;
  sdhci::testing::sim_sdhci<> dev{card};
  still_clock clock;
  drv_t drv;
  std::array<std::byte, 4096> mem{};
  rig() {
    (void)drv.init(dev.bus(), time::clock_ref(clock));
    // Straight to the transfer state, as sd::card's init leaves the card.
    for (auto c :
         {sd::command{0, 0, sd::response_type::none}, sd::command{55, 0, sd::response_type::r1},
          sd::command{41, 0x40ff8000, sd::response_type::r3},
          sd::command{55, 0, sd::response_type::r1},
          sd::command{41, 0x40ff8000, sd::response_type::r3},
          sd::command{55, 0, sd::response_type::r1},
          sd::command{41, 0x40ff8000, sd::response_type::r3},
          sd::command{55, 0, sd::response_type::r1},
          sd::command{41, 0x40ff8000, sd::response_type::r3},
          sd::command{2, 0, sd::response_type::r2}, sd::command{3, 0, sd::response_type::r6},
          sd::command{7, 0x45670000, sd::response_type::r1b}}) {
      waiter w;
      w.cmd = c;
      run(w);
    }
  }
  void run(waiter& w) {
    w.done = false;
    w.on_complete = &mark;
    drv.submit(w);
    while (!w.done) {
      dev.step();
      drv.poll();
    }
  }
};
} // namespace

BENCHMARK("sdhci: 4 KiB read, 8 blocks through the data port (driver and model)", n) {
  rig r;
  waiter w;
  for (std::uint64_t i = 0; i < n; ++i) {
    w.cmd = {sd::cmd::read_multiple_block, static_cast<std::uint32_t>(i % 512) * 8,
             sd::response_type::r1};
    w.data = sd::data_direction::read;
    w.blocks = 8;
    w.buffer = lease::borrow(std::span(r.mem));
    r.run(w);
    bench::do_not_optimize(w.status);
    waiter stop;
    stop.cmd = {sd::cmd::stop_transmission, 0, sd::response_type::r1b};
    r.run(stop);
  }
}

BENCHMARK("sdhci: CMD13 (a command with an R1 response)", n) {
  rig r;
  waiter w;
  for (std::uint64_t i = 0; i < n; ++i) {
    w.cmd = {sd::cmd::send_status, 0x45670000, sd::response_type::r1};
    w.data = sd::data_direction::none;
    r.run(w);
    bench::do_not_optimize(w.response[0]);
  }
}

VTR_BENCH_MAIN
