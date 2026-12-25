// Several disks, and one of them is the program's: it takes the one that has its file. The
// others are left as they are, and the drive says what each of them is.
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

vtr::task<void> prepare(drive_type& drive, const char* file) {
  co_await drive.erase_and_format();
  co_await drive.append(file, "the first day\n");
}

// Whether the disk has the diary. A disk with something else has not, and is not touched.
vtr::task<bool> is_ours(drive_type& drive, const char* name) {
  const bool ours = co_await drive.holds(diary);
  std::printf("%s: %s\n", name, ours ? "the diary is here" : "no diary");
  co_return ours;
}

vtr::task<void> write_down(drive_type& drive) {
  co_await drive.append(diary, "the second day\n");
  std::vector<char> memory(1000);
  const std::optional<std::string_view> all = co_await drive.load(diary, memory);
  std::printf("%.*s", static_cast<int>(all->size()), all->data());
}

vtr::task<void> try_to_write(drive_type& drive) {
  try {
    co_await drive.append(diary, "lost\n");
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
}

// A disk made of memory, and the drive on it.
struct bay {
  const char* name;
  std::vector<std::byte> memory = std::vector<std::byte>(2048 * 512);
  disk_type disk{{.volatile_cache = false}, memory, {}, {}};
  drive_type drive{disk};
};

int main() {
  bay fresh{.name = "a new disk"}, friends{.name = "a friend's"}, own{.name = "ours"};
  vtr::exec::run(prepare(friends.drive, "/holiday.txt"), friends.disk);
  vtr::exec::run(prepare(own.drive, diary), own.disk);

  for (bay* one : {&fresh, &friends, &own})
    if (vtr::exec::run(is_ours(one->drive, one->name), one->disk))
      vtr::exec::run(write_down(one->drive), one->disk);
  vtr::exec::run(try_to_write(fresh.drive), fresh.disk);
}
