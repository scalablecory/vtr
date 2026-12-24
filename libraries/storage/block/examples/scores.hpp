// A game's best score, kept on a disk that has no file system. Two blocks take turns, so that
// the score in force is never written over. Nothing here knows what kind of disk it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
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

template <vtr::io::block_device Disk>
vtr::task<void> put(Disk& disk, score what) {
  what.check = check_of(what);
  std::vector<std::byte> memory(disk.geometry().block_size);
  std::memcpy(memory.data(), &what, sizeof what);
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size()));
  const auto written = co_await disk.write_blocks(what.number % 2, std::move(bytes));
  written.status.value();
}

// Makes the two blocks the game's, whatever is on them: for a person to ask for, once.
template <vtr::io::block_device Disk>
vtr::task<void> prepare(Disk& disk) {
  co_await put(disk, {.number = 1});
  co_await put(disk, {.number = 2});
  const auto safe = co_await disk.flush();
  safe.value();
}

// Writes a score over the older of the two. Blocks without a score are somebody else's.
template <vtr::io::block_device Disk>
vtr::task<void> store(Disk& disk, std::uint32_t points) {
  const score in_force = co_await load(disk);
  if (in_force.number == 0)
    throw std::runtime_error("no score of this game is here, and something else may be");
  co_await put(disk, {.number = in_force.number + 1, .points = points});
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

// Call it at the start of the program, and before the next save when one has failed. A disk may
// go on showing a score that it lost, so the one in force is written once more, to its own block:
// the same bytes, which a power cut cannot make worse.
template <vtr::io::block_device Disk>
vtr::task<void> make_sure(Disk& disk) {
  const score in_force = co_await load(disk);
  if (in_force.number == 0)
    co_return;
  co_await put(disk, in_force);
  const auto safe = co_await disk.flush();
  safe.value();
}

} // namespace scores
