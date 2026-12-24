// Fuzz target: what the SDHOST block reports while requests run. The input gives, a step at
// a time, bits to raise in SDHSTS and what SDEDM reads once (any state, any FIFO level), and
// sometimes a word that appears in the FIFO. Whatever the block says, the driver may not
// put more into a lease than it holds, must end every request within its bounds, and must
// touch no register but the block's. Whether its data is right is not looked at: a block
// that lies about its FIFO's level cannot be read rightly.
#include <cstdlib>
#include <memory>
#include <vtr/bcm2835/testing/sdhost_model.hpp>

using namespace vtr;

namespace {
using driver = bcm2835::sdhost<bcm2835::testing::sdhost_model::space::bus_type>;
struct waiter : sd::request {
  bool done = false;
};
void mark(sd::request& r) noexcept { static_cast<waiter&>(r).done = true; }
// A millisecond passes at each reading, so that every bound ends within the run.
struct step_clock {
  time::instant at{};
  time::instant now() noexcept {
    at += time::milliseconds(1);
    return at;
  }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  sd::testing::sim_card card({.power_up_polls = 0});
  bcm2835::testing::sdhost_model dev(card);
  constexpr std::uint32_t bytes = 1024;
  const auto in = std::make_unique<std::byte[]>(bytes), out = std::make_unique<std::byte[]>(bytes);
  step_clock clock;
  waiter w[4];
  {
    driver host;
    host.init(dev.bus(), time::clock_ref(clock), {.core_hz = 250'000'000});
    w[0].cmd = {sd::cmd::read_multiple_block, 0, sd::response_type::r1};
    w[0].data = sd::data_direction::read;
    w[0].blocks = 2;
    w[0].buffer = lease::borrow({in.get(), bytes});
    w[1].cmd = {sd::cmd::write_multiple_block, 4, sd::response_type::r1};
    w[1].data = sd::data_direction::write;
    w[1].blocks = 2;
    w[1].buffer = lease::borrow({out.get(), bytes});
    w[1].buffer.append(bytes);
    w[2].cmd = {sd::cmd::send_csd, 0, sd::response_type::r2};
    w[3].cmd = {sd::cmd::stop_transmission, 0, sd::response_type::r1b}; // after w[1], a write
    for (auto& r : w) {
      r.on_complete = &mark;
      host.submit(r);
    }
    bool all = false;
    for (std::size_t steps = 0, at = 0; steps < 50'000 && !all; ++steps) {
      if (at + 4 <= size) {
        const std::uint32_t status = data[at] | (std::uint32_t{data[at + 1] & 7u} << 8);
        const std::uint32_t mode = data[at + 2] | (std::uint32_t{data[at + 3] & 1u} << 8);
        if ((data[at + 1] & 0x40) != 0)
          dev.raise(status);
        if ((data[at + 1] & 0x80) != 0)
          dev.set_edm(mode);
        if ((data[at + 3] & 0x80) != 0)
          dev.push(mode);
        at += 4;
      }
      dev.step();
      host.poll();
      all = true;
      for (auto& r : w)
        all &= r.done;
    }
    if (!all) // a request outlived its bounds
      std::abort();
  }
  if (w[0].buffer.size() > bytes || (w[0].status && w[0].buffer.size() != bytes))
    std::abort();
  if (dev.registers.faults() != 0)
    std::abort();
  return 0;
}
