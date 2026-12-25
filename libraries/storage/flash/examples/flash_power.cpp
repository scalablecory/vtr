// The test of settings.hpp: the power goes during a save, and again during the next one, at
// every pair of steps and with 300 kinds of damage each.
#include "settings.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

// guide: test
vtr::task<void> save_until_cut(memory_device& flash, int celsius) {
  try {
    co_await thermostat::save(flash, celsius);
  } catch (const vtr::io_failure&) { // the power is off
  }
}

vtr::task<void> two_cuts(memory_device& flash, unsigned first, unsigned second, int& lost) {
  const auto erased = co_await flash.erase(0, flash.geometry().bytes); // as a new chip is
  erased.value();
  co_await thermostat::save(flash, 18);
  co_await thermostat::save(flash, 19);
  flash.cut_at(first);
  co_await save_until_cut(flash, 21);
  flash.power_on();
  flash.cut_at(second);
  co_await save_until_cut(flash, 22);
  flash.power_on();
  const thermostat::settings kept = co_await thermostat::load(flash);
  const thermostat::settings later = co_await thermostat::load(flash);
  if (kept.number == 0 || kept.celsius < 19 || later.celsius != kept.celsius)
    ++lost;
}

void sweep(vtr::exec::executor& loop, vtr::sim::world& world, std::uint32_t program_unit) {
  int cuts = 0, lost = 0;
  for (std::uint64_t seed = 0; seed < 300; ++seed)
    for (unsigned first = 0; first < 4; ++first) // a save has four steps
      for (unsigned second = 0; second < 4; ++second, ++cuts) {
        std::array<std::byte, 8192> cells{};
        std::array<vtr::flash::unit_state, cells.size()> states{};
        const auto used = std::span(states).first(cells.size() / program_unit);
        memory_device flash(loop, cells, used, {.program_unit = program_unit, .seed = seed});
        vtr::exec::run(loop, two_cuts(flash, first, second, lost), world);
      }
  std::printf("programmed by %3u bytes: %d times two cuts, settings lost %d times\n", program_unit,
              cuts, lost);
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  for (const std::uint32_t program_unit : {1u, 16u, 256u})
    sweep(loop, world, program_unit);
}
