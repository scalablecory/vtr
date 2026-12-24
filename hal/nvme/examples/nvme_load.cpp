// Loads 16 MiB from an NVMe drive, eight requests at a time. The drive is a register model.
#include "nvme_bench.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/error.hpp>

namespace {

// guide: load
struct load_job {
  std::uint64_t block;       // the next one to read
  std::span<std::byte> into; // what is still to be filled: whole blocks
};

// Takes piece after piece of the job until none is left.
template <class Disk>
vtr::task<void> load_pieces(Disk& disk, load_job& job) {
  const auto shape = disk.geometry();
  const std::size_t largest = std::size_t{shape.max_transfer_blocks} * shape.block_size;
  while (!job.into.empty()) {
    const auto piece = job.into.first(std::min(largest, job.into.size()));
    const auto count = static_cast<std::uint32_t>(piece.size() / shape.block_size);
    const std::uint64_t block = job.block;
    job.into = job.into.subspan(piece.size());
    job.block += count;

    // The drive writes straight into the piece.
    const auto got = co_await disk.read_blocks(block, count, vtr::lease::borrow(piece));
    if (!got.status)
      vtr::io::raise_failure(got.status.error());
  }
}

// Fills `into`, which is whole blocks, with those from `first` on. Throws a vtr::failure when it
// did not work. Nobody else uses the drive meanwhile.
template <class Disk>
vtr::task<void> load(Disk& disk, std::uint64_t first, std::span<std::byte> into) {
  if (into.size() % disk.geometry().block_size != 0)
    vtr::io::raise_failure(vtr::io::error::invalid_argument);
  load_job job{first, into};
  co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),
                         load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),
                         load_pieces(disk, job), load_pieces(disk, job));
}
// guide: end

// Beside the loop: how many requests the drive has at once.
struct most_in_flight {
  bench<>& on;
  std::size_t most = 0;
  bool poll() noexcept {
    most = std::max(most, on.disk.in_flight());
    return false;
  }
};

vtr::task<void> load_and_check(bench<>& on, std::span<std::byte> picture,
                               const most_in_flight& seen) {
  try {
    co_await load(on.disk, 2048, picture);
  } catch (const vtr::failure& failed) {
    std::printf("not loaded: %s\n", failed.what());
    co_return;
  }
  const auto wanted = std::span(on.chip.media()).subspan(std::size_t{2048} * 512, picture.size());
  std::printf("%zu MiB in %llu requests, up to %zu at a time: %s\n", picture.size() >> 20,
              static_cast<unsigned long long>(on.disk.stats().reads), seen.most,
              std::ranges::equal(picture, wanted) ? "all there" : "wrong");
}

} // namespace

int main() {
  drive chip({.blocks = 65536});
  std::uint32_t mixed = 1;
  for (std::byte& each : chip.media())
    each = static_cast<std::byte>((mixed = mixed * 1664525 + 1013904223) >> 24);

  std::vector<std::byte> picture(16 << 20);
  bench<> on{.chip = chip};
  if (!on.start())
    return 1;
  most_in_flight seen{on};
  vtr::exec::run(on.loop, load_and_check(on, picture, seen), on.clock, seen, on.disk);
}
