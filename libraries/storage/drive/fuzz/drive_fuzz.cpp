// A stranger's disk in a drive: the input is a choice of the disk's size (its first byte) and the
// start of the disk (blocks of 512 bytes; the rest is zero). Whatever it holds, each call ends,
// with a value or with a vtr failure, and:
//  - holds() and load() on a closed drive write nothing;
//  - after a keep() that returned, load() gives its bytes, and what is on the disk before it does
//    not matter: a file beside, a table, a volume that needs a repair;
//  - after an append() that returned, the file ends with its bytes;
//  - the same after erase_and_format(), which then has to work.
// The file is in the first directory of a FAT12 or FAT16 volume, which has blocks of its own, so
// that no damaged table can put it into the file's clusters.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using namespace vtr;

namespace {

constexpr std::size_t block_size = 512;
constexpr std::size_t disk_blocks[2] = {256, 4400}; // for FAT12, and for FAT16
constexpr const char* path = "/OURS.TXT";
constexpr std::string_view kept = "what this program keeps\n";
constexpr std::string_view added = "and a line\n";

using device = block::memory_device<>;
using drive_type = fat::drive<device>;

void check(bool holds) {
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
task<bool> tried(task<void> call) {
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
bool returned(device& disk, task<void> call) { return exec::run(tried(std::move(call)), disk); }

void use(device& disk, drive_type& drive, std::span<char> memory) {
  std::optional<std::string_view> found;
  if (returned(disk, drive.keep(path, kept))) {
    check(returned(disk, drive.load(path, memory), &found));
    check(found && *found == kept);
  }
  if (returned(disk, drive.append(path, added)) && returned(disk, drive.load(path, memory), &found))
    check(found && found->ends_with(added));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  std::vector<std::byte> media(disk_blocks[data[0] % 2] * block_size);
  std::memcpy(media.data(), data + 1, std::min(size - 1, media.size()));
  const std::vector<std::byte> before = media;
  device disk({.block_size = block_size, .volatile_cache = false}, media, {}, {});
  drive_type drive(disk, {.ours = path});
  std::vector<char> memory(100);

  std::optional<std::string_view> found;
  bool there = false;
  const bool read = returned(disk, drive.load(path, memory), &found);
  if (returned(disk, drive.holds(path), &there) && read && found)
    check(there);
  check(media == before);

  use(disk, drive, memory);
  // On a drive that stays open, too.
  if (returned(disk, drive.open())) {
    use(disk, drive, memory);
    (void)returned(disk, drive.close());
  }
  (void)returned(disk, drive.repair());
  if (returned(disk, drive.erase_and_format())) {
    check(returned(disk, drive.keep(path, kept)));
    check(returned(disk, drive.load(path, memory), &found));
    check(found && *found == kept);
  }
  return 0;
}
