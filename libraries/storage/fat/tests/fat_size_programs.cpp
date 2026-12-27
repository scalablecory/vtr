// The programs of the README's table of sizes (sizes.json): PART 0 has the device alone, 1 mounts,
// makes and writes a file and unmounts, 2 calls mkdir() too, 3 lists a directory too, 4 calls
// remove() too, and 5 is 1 for names in every alphabet. Nothing runs them.
#include <cstddef>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/fat/fat.hpp>

namespace {

using device = vtr::block::memory_device<>;

#if PART > 0
#if PART == 5
using volume = vtr::fat::volume<device, 8, vtr::fat::all_letters>;
#else
using volume = vtr::fat::volume<device>;
#endif

[[gnu::noinline]] vtr::task<int> use(device& disk, std::span<std::byte> memory,
                                     std::string_view path) {
  volume on;
  if (const auto mounted = co_await on.mount(disk, memory); !mounted)
    co_return 1;
#if PART == 2
  if (const auto made = co_await on.mkdir("/2026"); !made)
    co_return 2;
#endif
  auto file = co_await on.open(path, {.create = true});
  if (!file)
    co_return 3;
  vtr::lease bytes = vtr::lease::borrow(memory.first(100));
  bytes.commit(100);
  if (const auto written = co_await on.write(*file, 0, std::move(bytes)); !written.first)
    co_return 4;
#if PART == 3
  vtr::fat::dir_cursor place = on.list(*file);
  if (const auto entry = co_await on.next(place); !entry)
    co_return 5;
#elif PART == 4
  if (const auto gone = co_await on.remove(path); !gone)
    co_return 6;
#endif
  const auto ended = co_await on.unmount();
  co_return ended ? 0 : 7;
}
#endif

vtr::task<void> go([[maybe_unused]] device& disk, std::span<std::byte> memory,
                   std::string_view path, int& out) {
#if PART > 0
  out = co_await use(disk, memory, path);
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
