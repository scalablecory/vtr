// The programs of the README's table of sizes (sizes.json): PART 0 has the device alone, 1 calls
// append(), 2 the same for ASCII names, 3 list() too, 4 keep() too, 5 load() alone, and with
// append() again 6 erase_and_format(), 7 erase_whole_disk(), 8 partition_to_erase() and
// erase_partition(). Nothing runs them.
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/fat/drive.hpp>

namespace {

using device = vtr::block::memory_device<>;

#if PART > 0
[[gnu::noinline]] vtr::task<int> use(device& disk, std::span<std::byte> memory,
                                     std::string_view path) {
#if PART == 2
  vtr::fat::drive<device, vtr::fat::ascii_letters> drive(disk, {.ours = "/log.csv"});
#else
  vtr::fat::drive<device> drive(disk, {.ours = "/log.csv"});
#endif
#if PART == 5
  const auto got = co_await drive.load(path, memory);
  co_return got ? static_cast<int>(got->size()) : 0;
#else
  co_await drive.append(path, std::as_bytes(std::span(path)));
#if PART == 3
  const auto all = co_await drive.list("/");
  co_return static_cast<int>(all.size());
#elif PART == 4
  co_await drive.keep(path, std::as_bytes(std::span(path)));
#elif PART == 6
  co_await drive.erase_and_format();
#elif PART == 7
  co_await drive.erase_whole_disk();
#elif PART == 8
  const auto shown = co_await drive.partition_to_erase();
  co_await drive.erase_partition(shown);
#endif
  co_return static_cast<int>(memory.size());
#endif
}
#endif

vtr::task<void> go([[maybe_unused]] device& disk, std::span<std::byte> memory,
                   std::string_view path, int& out) {
#if PART > 0
  try {
    out = co_await use(disk, memory, path);
  } catch (const vtr::failure&) {
    out = 9;
  }
#else
  out = static_cast<int>(memory.size() + path.size());
  co_return;
#endif
}

} // namespace

int main(int argc, char** argv) {
  std::vector<std::byte> media(2'000'000), log(100'000), memory(64'000);
  device disk({.volatile_cache = false}, media, {}, log);
  int out = 0;
  (void)vtr::start_detached(go(disk, memory, argc > 1 ? argv[1] : "/log.csv", out));
  while (disk.poll()) {
  }
  return out == 77;
}
