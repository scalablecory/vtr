// A thermostat goes from 19 to 21 degrees, and the power goes at each point of the save. Then
// it starts again and looks at what its flash holds.
#include "settings.hpp"

#include <array>
#include <cstdio>
#include <exception>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

vtr::task<void> change(memory_device& flash, const char* when) {
  const auto erased = co_await flash.erase(0, flash.geometry().bytes); // as a new chip is
  erased.value();
  co_await thermostat::save(flash, 18);
  co_await thermostat::save(flash, 19);
  bool said_so = false;
  try {
    co_await thermostat::save(flash, 21); // the power goes in here
    said_so = true;
  } catch (const vtr::io_failure&) {
  }
  flash.power_on();
  const thermostat::settings kept = co_await thermostat::load(flash);
  std::printf("%-30s %d degrees%s\n", when, kept.celsius, said_so ? "" : ", not reported as saved");
}

vtr::task<void> use(memory_device& flash) {
  try {
    co_await thermostat::save(flash, 21);
  } catch (const std::exception& e) {
    std::printf("a chip that is in use: %s; units erased: %llu\n", e.what(),
                static_cast<unsigned long long>(flash.stats().units_erased));
  }
}

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int step = 0;
  for (const char* when : {"cut while it erases:", "cut when that is done:",
                           "cut while it programs:", "cut when that is done:", "no cut:"}) {
    std::array<std::byte, 8192> cells{}; // two erase units of 4096 bytes
    std::array<vtr::flash::unit_state, cells.size()> states{};
    memory_device flash(loop, cells, states);
    // Before it come four steps to erase the chip, and two saves of four steps each.
    flash.cut_at(12 + static_cast<std::uint64_t>(step++));
    vtr::exec::run(loop, change(flash, when), world);
  }
  std::array<std::byte, 8192> cells{}; // never erased, so it reads as noise
  std::array<vtr::flash::unit_state, cells.size()> states{};
  memory_device flash(loop, cells, states);
  vtr::exec::run(loop, use(flash), world);
}
