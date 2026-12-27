// What drive_fuzz and drive_exfat_fuzz do with a stranger's disk. Whatever it holds, each call
// ends, with a value or with a vtr failure, and:
//  - what only reads (holds(), load(), read(), list(), free_bytes()) writes nothing on a closed
//    drive, and gives no more than was asked for;
//  - after a keep() that returned, load() gives its bytes, and what is on the disk before it does
//    not matter: a file beside, a table, a volume that needs a repair;
//  - after an append() that returned, the file ends with its bytes;
//  - an erase_and_format() that threw has written nothing, and partition_to_erase() writes
//    nothing; erase_partition() writes nothing outside of its partition;
//  - after an erase the drive keeps files and makes directories.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/drive/erase.hpp>
#include <vtr/drive/listing.hpp>
#include <vtr/exec/run.hpp>

namespace vtr::drive::fuzzing {

inline constexpr std::size_t block_size = 512;
inline constexpr const char* path = "/OURS.TXT";
inline constexpr std::string_view kept = "what this program keeps\n";
inline constexpr std::string_view added = "and a line\n";

using device = block::memory_device<>;

inline void check(bool holds) {
  if (!holds)
    __builtin_trap();
}

// Whether the call returned, and did not throw a vtr failure.
template <class T>
task<bool> tried(task<T> call, T& value) {
  try {
    value = co_await std::move(call);
    co_return true;
  } catch (const failure&) {
  }
  co_return false;
}
inline task<bool> tried(task<void> call) {
  try {
    co_await std::move(call);
    co_return true;
  } catch (const failure&) {
  }
  co_return false;
}
template <class T>
bool returned(device& disk, task<T> call, T* value) {
  return exec::run(tried(std::move(call), *value), disk);
}
inline bool returned(device& disk, task<void> call) {
  return exec::run(tried(std::move(call)), disk);
}

template <class Drive>
void keep_and_append(device& disk, Drive& drive, std::span<char> memory) {
  std::optional<std::string_view> found;
  if (returned(disk, drive.keep(path, kept))) {
    check(returned(disk, drive.load(path, memory), &found));
    check(found && *found == kept);
  }
  if (returned(disk, drive.append(path, added)) && returned(disk, drive.load(path, memory), &found))
    check(found && found->ends_with(added));
}

// The partition that a person would be shown, and then erased: only its bytes change.
template <class Drive>
void erase_shown(device& disk, Drive& drive, std::span<std::byte> media) {
  const std::vector<std::byte> before(media.begin(), media.end());
  partition_there there;
  const bool shown = returned(disk, drive.partition_to_erase(), &there);
  check(std::equal(before.begin(), before.end(), media.begin()));
  if (!shown)
    return;
  const std::uint64_t first = there.part.first * block_size, end = first + there.bytes;
  check(first >= block_size && first < end && end <= media.size());
  (void)returned(disk, drive.erase_partition(there)); // one that is too small is refused
  check(std::equal(before.begin(), before.begin() + static_cast<std::ptrdiff_t>(first),
                   media.begin()));
  check(std::equal(before.begin() + static_cast<std::ptrdiff_t>(end), before.end(),
                   media.begin() + static_cast<std::ptrdiff_t>(end)));
}

// `Drive`: a drive over `device`. The disk is `media`, which it writes to.
template <class Drive>
void use_disk(std::span<std::byte> media) {
  const std::vector<std::byte> before(media.begin(), media.end());
  device disk({.block_size = block_size, .volatile_cache = false}, media, {}, {});
  Drive drive(disk, {.ours = path});
  std::vector<char> memory(100);

  std::optional<std::string_view> found;
  bool there = false;
  const bool read = returned(disk, drive.load(path, memory), &found);
  if (returned(disk, drive.holds(path), &there) && read && found)
    check(there);
  listing files;
  std::uint64_t free = 0;
  if (returned(disk, drive.list("/", {.at_most = 50}), &files))
    check(files.size() <= 50);
  if (returned(disk, drive.read(path, 3, memory), &found) && found)
    check(found->size() <= memory.size());
  if (returned(disk, drive.free_bytes(), &free))
    check(free <= media.size());
  check(std::equal(before.begin(), before.end(), media.begin()));

  (void)returned(disk, drive.make_directory("/logs/May"));
  (void)returned(disk, drive.list("/logs"), &files);
  (void)returned(disk, drive.remove("/logs/May"), &there);
  (void)returned(disk, drive.remove(path), &there);
  keep_and_append(disk, drive, memory);
  // On a drive that stays open, too.
  if (returned(disk, drive.open())) {
    keep_and_append(disk, drive, memory);
    (void)returned(disk, drive.close());
  }
  (void)returned(disk, drive.repair());
  const std::vector<std::byte> used(media.begin(), media.end());
  bool erased = returned(disk, drive.erase_and_format());
  if (!erased) { // refused: nothing is written
    check(std::equal(used.begin(), used.end(), media.begin()));
    erase_shown(disk, drive, media);
    erased = returned(disk, drive.erase_whole_disk());
  }
  if (erased) {
    check(returned(disk, drive.keep(path, kept)));
    check(returned(disk, drive.load(path, memory), &found));
    check(found && *found == kept);
    check(returned(disk, drive.make_directory("/logs/May")));
    check(returned(disk, drive.list("/logs"), &files) && files.size() == 1 && files.is_whole());
    check(returned(disk, drive.remove("/logs/May"), &there) && there);
    check(returned(disk, drive.holds("/logs/May"), &there) && !there);
  }
}

} // namespace vtr::drive::fuzzing
