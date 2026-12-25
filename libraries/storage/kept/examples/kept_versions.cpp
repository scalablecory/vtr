// The thermostat's next version keeps one setting more. It takes over what the older version
// saved; the older version, put back on the device, does not wipe what the newer one saved.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

struct settings_1 { // as version 1 of the program had them: never change it
  std::int32_t celsius = 20;
};
struct settings {
  std::int32_t celsius = 20;
  std::uint8_t night_from = 22;
  std::uint8_t spare[3] = {}; // the compiler would leave these bytes unused
};

vtr::task<void> older_program(vtr::flash::device auto& chip, std::int32_t wanted) {
  auto kept = vtr::kept::value<settings_1>(chip, {.name = "thermostat", .version = 1});
  try {
    co_await kept.save({.celsius = wanted});
    std::printf("version 1 saved %d degrees\n", wanted);
  } catch (const vtr::failure& e) {
    std::printf("version 1: %s\n", e.what());
  }
}

// guide: part
// What this version saved, or the older one, or nobody.
vtr::task<settings> load(auto& kept) {
  try {
    const settings now = co_await kept.load_or(settings{});
    co_return now;
  } catch (const vtr::state_conflict& e) {
    if (!e.is(vtr::kept::error::other_version))
      throw;
  }
  const std::optional<settings_1> old = co_await kept.template load_as<settings_1>(1);
  co_return settings{.celsius = old ? old->celsius : 20};
}
// guide: end

vtr::task<void> newer_program(vtr::flash::device auto& chip) {
  auto kept = vtr::kept::value<settings>(chip, {.name = "thermostat", .version = 2});
  try {
    settings now = co_await load(kept);
    std::printf("version 2 found %d degrees, night from %d\n", now.celsius, now.night_from);
    now.night_from = 23;
    co_await kept.save(now);
  } catch (const vtr::failure& e) {
    std::printf("version 2: %s\n", e.what());
  }
}

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  std::vector<std::byte> cells(8192, std::byte{0xff});
  std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);
  vtr::flash::memory_device chip(loop, cells, states);

  vtr::exec::run(loop, older_program(chip, 19), world);
  vtr::exec::run(loop, newer_program(chip), world);
  vtr::exec::run(loop, newer_program(chip), world);
  vtr::exec::run(loop, older_program(chip, 21), world);
  vtr::exec::run(loop, newer_program(chip), world);
}
