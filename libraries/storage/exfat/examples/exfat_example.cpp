// exfat: formats a 4 MiB simulated disk, makes a directory and a file with a long name,
// reads it back, renames it, lists the directory and checks the volume.
#include <cstdio>
#include <cstring>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/format.hpp>

using namespace vtr;

namespace {
constexpr std::size_t blocks = 8192;
alignas(64) std::byte media[blocks * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte cache_mem[8 * 512];
alignas(64) std::byte scratch_mem[16 * 512];
alignas(64) std::byte data_mem[512];
std::uint32_t upcase_mem[exfat::upcase_room];
std::uint64_t bitmap[2 * ((blocks + 63) / 64)];
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9
using volume = exfat::volume<device, 8>;

task<void> demo(device& d, volume& v, bool& ok) {
  auto l = co_await exfat::format(d, scratch_mem, {.label = "EXAMPLE"});
  if (!l || !co_await v.mount(d, cache_mem, upcase_mem))
    co_return;
  if (!co_await v.mkdir("/Notes"))
    co_return;
  auto f = co_await v.open("/Notes/A note with a long name.txt", {.create = true});
  if (!f)
    co_return;
  const char text[] = "Hello from vtr::exfat\n";
  lease w = lease::borrow(data_mem);
  std::memcpy(w.append(sizeof text - 1).data(), text, sizeof text - 1);
  auto [written, back] = co_await v.write(*f, 0, std::move(w));
  if (!written)
    co_return;
  back.clear();
  auto [n, r] = co_await v.read(*f, 0, std::move(back));
  if (!n)
    co_return;
  std::printf("read %zu bytes: %.*s", *n, static_cast<int>(*n),
              reinterpret_cast<const char*>(r.bytes().data()));
  if (!co_await v.rename("/Notes/A note with a long name.txt", "/Notes/Renamed note.txt"))
    co_return;
  auto dir = co_await v.open("/notes", {.write = false});
  if (!dir)
    co_return;
  exfat::dir_cursor c = v.list(*dir);
  for (auto e = co_await v.next(c); e; e = co_await v.next(c))
    std::printf("  /Notes/%.*s (%llu bytes, %s)\n", static_cast<int>(e->name_size), e->name.data(),
                static_cast<unsigned long long>(e->size),
                e->contiguous ? "contiguous" : "FAT chain");
  auto report = co_await exfat::check(v, bitmap);
  if (!report)
    co_return;
  std::printf("check: %u files, %u directories, %u clusters used, %s\n", report->files,
              report->directories, report->used_clusters, report->clean() ? "clean" : "damaged");
  ok = report->clean() && static_cast<bool>(co_await v.unmount());
}
} // namespace

int main() {
  device d({.block_size = 512, .volatile_cache = false}, media, {}, log_bytes);
  static volume v;
  bool ok = false;
  start_detached(demo(d, v, ok));
  while (d.poll()) {
  }
  return ok ? 0 : 1;
}
