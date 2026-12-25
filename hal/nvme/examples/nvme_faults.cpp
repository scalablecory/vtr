// Saves a block on drives that fail, each in its own way, and says what the program learns.
#include "save_block.hpp"

#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/nvme/testing/sim_pc.hpp> // the simulated PC: only a bench needs it
#include <vtr/sim/world.hpp>

namespace {

namespace nvme = vtr::nvme;
using vtr::time::seconds;

// guide: life
// It writes without a look at what is there, because these drives are the bench's own.
template <class Drive>
vtr::task<void> life(Drive& drive, vtr::pci::address place, vtr::machine::msi_message line,
                     vtr::exec::executor& time, std::span<std::byte> block) {
  auto began = time.now();
  try {
    co_await drive.start(place, {.interrupt = line, .time_limit = seconds(30)});
    began = time.now();
    co_await save(drive, 7, block);
    std::puts("saved");
  } catch (const vtr::failure& failed) {
    std::printf("%s\n%14s after %d s\n", failed.what(), "",
                static_cast<int>((time.now() - began).ns / 1'000'000'000));
  }
}
// guide: end

// guide: again
// Writes the block until it is on the medium, on a drive that may be switched off meanwhile.
template <class Drive>
vtr::task<void> persist(Drive& drive, std::span<std::byte> block) {
  for (int tries = 0; tries < 3; ++tries) {
    if (!co_await drive.find_medium()) // starts it again, if it is off
      break;
    try {
      co_await save(drive, 7, block);
      std::printf("saved at try %d\n", tries + 1);
      co_return;
    } catch (const vtr::io_failure&) {
      // find_medium() waits as long as the drive needs, before the next try.
    }
  }
  std::puts("not saved");
}
// guide: end

template <class Drive>
vtr::task<void> come_back(Drive& drive, vtr::pci::address place, vtr::machine::msi_message line,
                          std::span<std::byte> block) {
  co_await drive.start(place, {.interrupt = line});
  co_await persist(drive, block);
}

} // namespace

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  nvme::testing::sim_pc pc(world);
  nvme::drive drive(pc, time);
  alignas(4) std::array<std::byte, 512> block{};
  const auto try_on = [&](const char* name, std::size_t slot) {
    std::printf("%-14s ", name);
    vtr::exec::run(time, life(drive, pc.place(slot), pc.line(0), time, block), world, pc, drive);
  };

  // guide: drives
  try_on("good:", pc.add());

  const auto worn = pc.add();
  pc.drive(worn).force_status = 0x281; // "unrecovered read error"
  try_on("worn:", worn);

  const auto locked = pc.add();
  pc.drive(locked).chosen().write_protected = true;
  try_on("locked:", locked);

  const auto silent = pc.add({.mute_after = 6}); // it answers its start, and then no more
  try_on("silent:", silent);

  const auto pulled = pc.add({.mute_after = 6});
  world.after(seconds(5), [&] { pc.pull(pulled); });
  try_on("pulled out:", pulled);

  try_on("dead:", pc.add({.never_ready = true}));
  try_on("foreign:", pc.add({.metadata_bytes = 8}));
  try_on("empty slot:", 15);
  // guide: end

  // The silent one has come to its senses while it was off.
  pc.drive(silent).chosen().answers = 6;
  world.after(seconds(10), [&] { pc.drive(silent).chosen().answers = -1; });
  std::printf("%-14s ", "back again:");
  vtr::exec::run(time, come_back(drive, pc.place(silent), pc.line(0), block), world, pc, drive);
}
