// A thermostat goes from 19 to 21 degrees, and the power goes at each point of the save, with a
// hundred kinds of damage each. Then it starts again and looks at what its flash holds.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>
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

// The obvious way: erase the place, and write the new settings there.
vtr::task<void> overwrite(memory_device& flash, settings next) {
  const auto erased = co_await flash.erase(0, flash.geometry().erase_unit);
  erased.value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(&next, 1)));
  bytes.commit(sizeof next);
  const auto written = co_await flash.program(0, std::move(bytes));
  written.status.value();
}
vtr::task<settings> read_back(memory_device& flash) {
  settings found;
  const auto bytes = std::as_writable_bytes(std::span(&found, 1));
  const auto read = co_await flash.read(0, sizeof found, vtr::lease::borrow(bytes));
  read.status.value();
  co_return found;
}

// With vtr::kept: two copies take turns, and it knows which one is whole.
vtr::task<void> keep(memory_device& flash, settings next) {
  auto kept = vtr::kept::value<settings>(flash, {.name = "thermostat"});
  co_await kept.save(next);
}
vtr::task<settings> load(memory_device& flash) {
  auto kept = vtr::kept::value<settings>(flash, {.name = "thermostat"});
  const settings now = co_await kept.load_or({});
  co_return now;
}

// False: the power went.
vtr::task<bool> finished(vtr::task<void> work) {
  try {
    co_await std::move(work);
    co_return true;
  } catch (const vtr::io_failure&) {
  }
  co_return false;
}

void try_it(const char* name, auto save, auto look) {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int cuts = 0, old = 0, wanted = 0;
  for (std::uint64_t seed = 0; seed < 100; ++seed)
    for (unsigned step = 0;; ++step) {
      std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
      std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);
      memory_device flash(loop, cells, states, {.seed = seed});
      vtr::exec::run(loop, save(flash, {19}), world);
      flash.cut_at(step);
      if (vtr::exec::run(loop, finished(save(flash, {21})), world))
        break; // it has no step of this number
      flash.power_on();
      const settings found = vtr::exec::run(loop, look(flash), world);
      ++cuts;
      old += found.celsius == 19;
      wanted += found.celsius == 21;
    }
  std::printf("%s %4d power cuts, then 19 degrees %3d times, 21 degrees %3d, neither %3d\n", name,
              cuts, old, wanted, cuts - old - wanted);
}

int main() {
  try_it("written over:", overwrite, read_back);
  try_it("with kept:   ", keep, load);
}
