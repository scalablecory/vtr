// Several disks, and one of them is the program's: it takes the one that has its file. The
// others are left as they are.
#include <array>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using disk_type = vtr::block::memory_device<>;
using drive_type = vtr::fat::drive<disk_type>;

constexpr const char* diary = "/cellar-diary.txt"; // a name that no other program gives

// Writes to the disk if it has the diary. A disk that fails is said, and the next one is tried.
vtr::task<void> look_at(drive_type& drive, const char* name) {
  try {
    if (!co_await drive.holds(diary)) {
      std::printf("%s: no diary\n", name);
      co_return;
    }
    co_await drive.append(diary, "the second day\n");
    std::array<char, 1000> memory; // a longer diary throws
    const std::string_view all = (co_await drive.load(diary, memory)).value_or("");
    std::printf("%s: the diary is here\n%.*s", name, static_cast<int>(all.size()), all.data());
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

vtr::task<void> prepare(disk_type& disk, const char* file) {
  drive_type drive(disk, {.ours = file});
  co_await drive.erase_and_format();
  co_await drive.append(file, "the first day\n");
}

// A disk made of memory, and the drive on it.
struct bay {
  const char* name;
  std::vector<std::byte> memory = std::vector<std::byte>(2048 * 512);
  disk_type disk{{.volatile_cache = false}, memory, {}, {}};
  drive_type drive{disk, {.ours = diary}};
};

int main() {
  bay fresh{.name = "a new disk"}, friends{.name = "a friend's"}, own{.name = "ours"};
  vtr::exec::run(prepare(friends.disk, "/holiday.txt"), friends.disk);
  vtr::exec::run(prepare(own.disk, diary), own.disk);

  for (bay* one : {&fresh, &friends, &own})
    vtr::exec::run(look_at(one->drive, one->name), one->disk);
}
