// Saves a block on drives that fail, each in its own way, and says what the program learns.
#include "disk_guard.hpp"
#include "nvme_bench.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/io/error.hpp>

namespace {

// guide: why
const char* why(nvme::init_error e) {
  using enum nvme::init_error;
  switch (e) {
  case absent:
    return "nobody answers at its registers";
  case disable_timeout:
  case ready_timeout:
  case admin_timeout:
    return "it does not answer in time";
  case controller_fatal:
  case admin_failed:
    return "it reports a failure of its own";
  case no_namespace:
    return "there is no storage on it, or not under this number";
  case no_memory:
    return "the memory is too small, not on a multiple of 4096, or out of the drive's reach";
  default:
    return "this driver does not know how to work with it";
  }
}
// guide: end

// guide: save
// When this returns, the block is on the drive and outlives a power cut. `block` is full blocks of
// yours, `at` a place on the drive that is yours too: what was there is gone.
template <class Disk>
vtr::task<void> save(Disk& disk, std::uint64_t at, vtr::lease block) {
  const auto done = co_await disk.write_blocks(at, std::move(block), {}, vtr::io::block_write::fua);
  if (!done.status)
    vtr::io::raise_failure(done.status.error());
}
// guide: end

vtr::task<void> life(bench<>& on, vtr::lease block) {
  try {
    co_await guarded(on.disk, on.loop, save(on.disk, 7, std::move(block)));
    std::puts("saved");
  } catch (const vtr::failure& failed) {
    std::printf("%s, after %d s\n", failed.what(),
                static_cast<int>(on.clock.now().ns / 1'000'000'000));
  }
}

void try_on(const char* name, drive& chip, void (*trouble)(drive&) = [](drive&) {}) {
  std::printf("%-12s ", name);
  bench<> on{.chip = chip};
  if (const auto started = on.start(); !started) {
    std::printf("does not start: %s\n", why(started.error()));
    return;
  }
  trouble(chip);
  alignas(4) std::array<std::byte, 512> storage{};
  vtr::lease block = vtr::lease::borrow(storage);
  block.commit(storage.size());
  on.run(life(on, std::move(block)));
}

} // namespace

int main() {
  // guide: drives
  drive good;
  try_on("good:", good);

  drive worn;
  worn.force_status = 0x281; // "unrecovered read error"
  try_on("worn:", worn);

  drive locked({.write_protected = true});
  try_on("locked:", locked);

  drive silent;
  silent.stall = true; // it takes requests and never answers
  try_on("silent:", silent);

  drive broken;
  broken.stall = true;
  try_on("broken:", broken, [](drive& chip) { chip.set_fatal(); }); // after it has started

  drive dead({.never_ready = true});
  try_on("dead:", dead);

  drive gone({.absent = true});
  try_on("gone:", gone);
  // guide: end
}
