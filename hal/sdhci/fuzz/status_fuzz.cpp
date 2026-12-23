// Fuzz target: what an SD host controller reports while a request runs. The driver comes up
// over the register model and runs a mix of requests (a two-block read, a two-block write,
// an R2 command, an R1b command); the input supplies, per step, status bits raised in the
// Normal and Error Interrupt Status (hostile: a Buffer Read Ready past the last block, a
// Transfer Complete before the data, any error at any time). Whatever the controller says,
// the driver may not append more than a lease holds, must complete every request (the run
// is bounded) and must not touch the registers with anything but 32-bit accesses.
#include "sim_sdhci.hpp"

#include <cstdlib>

using namespace vtr;

namespace {
using drv_t = sdhci::host<sdhci::testing::sim_sdhci<>::space::bus_type>;
struct waiter : sd::request {
  bool done = false;
};
void mark(sd::request& r) noexcept { static_cast<waiter&>(r).done = true; }
// Time moves 1 ms per reading, so an inhibit wait ends within the bounded run.
struct step_clock {
  time::instant t{};
  time::instant now() noexcept {
    t += time::milliseconds(1);
    return t;
  }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  sd::testing::card_options co;
  co.power_up_polls = 0;
  sd::testing::sim_card card(co);
  sdhci::testing::sim_sdhci dev(card);
  std::array<std::byte, 2048> mem{};
  step_clock clock;
  {
    drv_t drv;
    if (!drv.init(dev.bus(), time::clock_ref(clock)))
      std::abort();
    waiter w[4];
    w[0].cmd = {sd::cmd::read_multiple_block, 0, sd::response_type::r1};
    w[0].data = sd::data_direction::read;
    w[0].blocks = 2;
    w[0].buffer = lease::borrow(std::span(mem).first(1024));
    w[1].cmd = {sd::cmd::write_multiple_block, 4, sd::response_type::r1};
    w[1].data = sd::data_direction::write;
    w[1].blocks = 2;
    w[1].buffer = lease::borrow(std::span(mem).subspan(1024, 1024));
    w[1].buffer.append(1024);
    w[2].cmd = {sd::cmd::send_csd, 0, sd::response_type::r2};
    w[3].cmd = {sd::cmd::select_card, 0, sd::response_type::r1b};
    for (auto& x : w) {
      x.on_complete = &mark;
      drv.submit(x);
    }
    std::size_t at = 0;
    for (int steps = 0; steps < 20000; ++steps) {
      if (at + 4 <= size) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, data + at, 4);
        at += 4;
        dev.s.raise(sdhci::reg::interrupt_status::offset, bits);
      }
      dev.step();
      drv.poll();
      bool all = true;
      for (auto& x : w)
        all &= x.done;
      if (all)
        break;
    }
    drv.shutdown(); // whatever is left completes with closed
    for (auto& x : w) {
      if (!x.done)
        std::abort();
      if (x.buffer.size() > x.buffer.capacity())
        std::abort();
    }
    if (w[0].buffer.size() > 1024)
      std::abort();
  }
  if (dev.s.faults() != 0)
    std::abort();
  return 0;
}
