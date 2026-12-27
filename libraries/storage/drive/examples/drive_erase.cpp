// A recorder makes the disk in its slot usable when somebody presses a button. What it does not
// take, it shows to that person first. The disks are pieces of memory here.
#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/identify.hpp>

using disk_type = vtr::block::memory_device<>;
using drive_type = vtr::fat::drive<disk_type>;

constexpr const char* tape = "/tape-recorder.txt"; // a name that no other program gives

// guide: button
// Whoever pressed the button has read that the disk will be erased.
vtr::task<bool> make_usable(drive_type& drive) {
  try {
    co_await drive.erase_and_format();
    std::puts("ready");
    co_return true;
  } catch (const vtr::failure& e) {
    std::printf("not erased: %s\n", e.what());
    co_return false;
  }
}

// For a disk that was refused. `ask` shows its text to the person, and waits for yes or no.
vtr::task<void> ask_and_erase(drive_type& drive, auto ask) {
  try {
    const vtr::drive::partition_there there = co_await drive.partition_to_erase();
    std::array<char, 200> text;
    std::snprintf(text.data(), text.size(), "partition %u, %llu KiB: %s. Erase it?",
                  unsigned{there.part.number}, static_cast<unsigned long long>(there.bytes / 1024),
                  vtr::partition::describe(there.holds));
    const bool yes = co_await ask(text.data());
    if (!yes)
      co_return;
    co_await drive.erase_partition(there); // throws when it is another one by now
    std::puts("ready");
  } catch (const vtr::failure& e) {
    std::printf("not erased: %s\n", e.what());
  }
}
// guide: end

vtr::task<bool> says_no(const char* text) {
  std::printf("%s no\n", text);
  co_return false;
}

vtr::task<bool> says_yes(const char* text) {
  std::printf("%s yes\n", text);
  co_return true;
}

// A disk of 2 MiB with one partition for Linux, and something of Linux's in it.
std::vector<std::byte> linux_disk() {
  std::vector<std::byte> disk(4096 * 512);
  const vtr::partition::mbr_entry entry{.type = 0x83, .first = 1024, .count = 2048};
  if (!vtr::partition::build_mbr(std::span(disk).first(512), std::span(&entry, 1), 0x7a3e, 4096))
    std::puts("no table");
  disk[1024 * 512 + 1080] = std::byte{0x53}; // where ext4 has its mark
  disk[1024 * 512 + 1081] = std::byte{0xef};
  return disk;
}

vtr::task<void> press(const char* name, drive_type& drive) {
  std::printf("-- %s\n", name);
  const bool is_ready = co_await make_usable(drive);
  if (is_ready)
    co_return;
  co_await ask_and_erase(drive, says_no);
  co_await ask_and_erase(drive, says_yes);
}

int main() {
  std::vector<std::byte> blank(4096 * 512), used = linux_disk();
  for (auto [name, memory] : {std::pair{"a new disk", &blank}, std::pair{"a Linux disk", &used}}) {
    disk_type disk({.volatile_cache = false}, *memory, {}, {});
    drive_type drive(disk, {.ours = tape});
    vtr::exec::run(press(name, drive), disk);
  }
}
