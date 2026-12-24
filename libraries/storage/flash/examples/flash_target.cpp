// Target program (decision 0245, proposed): it is not built, and `vtr::kept` does not exist yet.
//
// A thermostat keeps its settings in raw flash. The power goes during a save, and then the
// thermostat starts again.
#include <cstdint>
#include <cstdio>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

struct settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
};

// The same for each vtr::flash::device: this one in memory, or a chip on SPI.
vtr::task<void> thermostat(vtr::flash::device auto& chip, std::int32_t wanted) {
  auto kept = vtr::kept::value<settings>(chip, {.name = "thermostat"});
  try {
    settings now = (co_await kept.load()).value_or(settings{});
    std::printf("it was set to %d degrees\n", now.celsius);
    now.celsius = wanted;
    co_await kept.save(now); // when it returns, a power cut cannot take them away
    std::printf("saved: %d degrees\n", now.celsius);
  } catch (const vtr::failure& e) {
    std::printf("not saved: %s\n", e.what());
  }
}

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
  std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);
  vtr::flash::memory_device chip(loop, cells, states);

  vtr::exec::run(loop, thermostat(chip, 19), world);
  chip.cut_at(1);
  vtr::exec::run(loop, thermostat(chip, 21), world);
  chip.power_on();
  vtr::exec::run(loop, thermostat(chip, 22), world);

  cells.assign(cells.size(), std::byte{0x5a}); // now somebody else's chip
  states.assign(states.size(), vtr::flash::unit_state::programmed);
  vtr::exec::run(loop, thermostat(chip, 23), world);
}
// it was set to 20 degrees
// saved: 19 degrees
// it was set to 19 degrees
// not saved: not connected
// it was set to 19 degrees
// saved: 22 degrees
// not saved: something else is kept in this place: nothing was changed
