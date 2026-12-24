// A game's best score, kept on a disk that has no file system. Two blocks take turns, so that
// the score in force is never written over. Nothing here knows what kind of disk it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

namespace scores {

struct score {
  std::uint32_t number = 0; // of the save that wrote it; 0: there is none
  std::uint32_t points = 0;
  std::uint32_t check = 0;
};

// FNV-1a of what `check` protects: a half written block does not have the right one.
inline std::uint32_t check_of(const score& s) {
  std::uint32_t hash = 2166136261u;
  for (const std::byte b : std::as_bytes(std::span(&s, 1)).first(offsetof(score, check)))
    hash = (hash ^ std::to_integer<std::uint32_t>(b)) * 16777619u;
  return hash;
}

// The newest score on blocks 0 and 1. A block that cannot be read throws: it may hold the
// newest one.
template <vtr::io::block_device Disk>
vtr::task<score> load(Disk& disk) {
  std::vector<std::byte> memory(disk.geometry().block_size);
  score newest;
  for (std::uint64_t block = 0; block < 2; ++block) {
    const auto read = co_await disk.read_blocks(block, 1, vtr::lease::borrow(memory));
    read.status.value();
    score found;
    std::memcpy(&found, read.buffer.bytes().data(), sizeof found);
    if (found.check == check_of(found) && found.number > newest.number)
      newest = found;
  }
  co_return newest;
}

// Writes a score over the older of the two.
template <vtr::io::block_device Disk>
vtr::task<void> store(Disk& disk, std::uint32_t points) {
  const score in_force = co_await load(disk);
  score next{.number = in_force.number + 1, .points = points};
  next.check = check_of(next);
  std::vector<std::byte> memory(disk.geometry().block_size);
  std::memcpy(memory.data(), &next, sizeof next);
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size()));
  const auto written = co_await disk.write_blocks(next.number % 2, std::move(bytes));
  written.status.value();
}

// The same, and does not return before the score would survive a power cut. The first flush is
// for the score in force: a save that was broken off may have left it in the disk's cache.
template <vtr::io::block_device Disk>
vtr::task<void> save(Disk& disk, std::uint32_t points) {
  const auto old_one_safe = co_await disk.flush();
  old_one_safe.value();
  co_await store(disk, points);
  const auto new_one_safe = co_await disk.flush();
  new_one_safe.value();
}

} // namespace scores
