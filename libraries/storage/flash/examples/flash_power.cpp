// A test of a program that keeps something in flash: the power goes during a save, and again
// during the next one, at every pair of steps and with 20 kinds of damage each.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

struct settings {
  std::int32_t celsius = 20;
};
auto place_of(memory_device& flash) {
  return vtr::kept::value<settings>(flash, {.name = "thermostat"});
}

// guide: test
// Each start of the program is new: it knows nothing of the one before. False: it was cut.
vtr::task<bool> set(memory_device& flash, std::int32_t celsius) {
  auto kept = place_of(flash);
  try {
    co_await kept.save({celsius});
    co_return true;
  } catch (const vtr::io_failure&) { // the power is off
  }
  co_return false;
}
vtr::task<std::int32_t> read(memory_device& flash) {
  auto kept = place_of(flash);
  const settings now = co_await kept.load_or(settings{.celsius = 0});
  co_return now.celsius;
}

struct count {
  int cuts = 0, lost = 0;
};
// 19 degrees are saved. Then two saves are cut, the second one after a new start.
void two_cuts(vtr::exec::executor& loop, vtr::sim::world& world, std::uint32_t program_unit,
              count& all) {
  for (std::uint64_t seed = 0; seed < 20; ++seed)
    for (unsigned first = 0, second = 0;;) {
      std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
      std::vector<vtr::flash::unit_state> states(cells.size() / program_unit,
                                                 vtr::flash::unit_state::erased);
      memory_device flash(loop, cells, states,
                          {.program_unit = program_unit,
                           .damage = vtr::flash::cut_damage::whole_page,
                           .unspecified = vtr::flash::unspecified_reads::settle_at_start,
                           .seed = seed});
      vtr::exec::run(loop, set(flash, 19), world);
      flash.cut_at(first);
      if (vtr::exec::run(loop, set(flash, 21), world))
        break; // it has no step number `first`
      flash.power_on();
      flash.cut_at(second);
      const bool saved = vtr::exec::run(loop, set(flash, 22), world);
      flash.power_on();
      const std::int32_t found = vtr::exec::run(loop, read(flash), world);
      all.cuts += saved ? 1 : 2;
      all.lost += saved ? found != 22 : found != 19 && found != 21 && found != 22;
      first += saved ? 1 : 0; // the next pair of steps
      second = saved ? 0 : second + 1;
    }
}
// guide: end

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  for (const std::uint32_t program_unit : {1u, 16u, 256u}) {
    count all;
    two_cuts(loop, world, program_unit, all);
    std::printf("programmed by %3u bytes: %5d power cuts, settings lost %d times\n", program_unit,
                all.cuts, all.lost);
  }
}
