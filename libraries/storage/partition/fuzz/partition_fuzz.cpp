// Untrusted disks: the input is a disk image (512-byte blocks, at most 128 blocks; the
// first byte of the input picks a size bias so headers can claim LBAs past the data). The
// table reader runs over the simulated device; whatever it returns must be inside the disk.
#include <cstdint>
#include <cstring>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

using namespace vtr;
namespace pt = vtr::partition;

namespace {
alignas(64) std::byte image[128 * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte scratch_mem[512];
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9

task<void> run(device& d, lease& s, bool& done) {
  auto t = co_await pt::read_table<8>(d, s);
  if (t) {
    for (const auto& p : t->partitions())
      if (p.count == 0 || p.first + p.count > d.geometry().block_count)
        __builtin_trap();
    if (t->count > 8)
      __builtin_trap();
  }
  // identify() and read_table() agree on whether there is a table, damaged or not.
  const auto what = co_await pt::identify(d, s);
  if (!what || (*what == pt::contents::table) != (!t || t->k != pt::kind::none))
    __builtin_trap();
  // first_block_says() too, and it knows each volume that identify() knows.
  std::byte first[512];
  std::memcpy(first, image, sizeof first);
  const auto says = pt::first_block_says(first, d.geometry().block_count);
  if ((says == pt::contents::table) != (*what == pt::contents::table) ||
      (pt::volume_in(std::span<const std::byte>(image, 512)) && *what != pt::contents::table &&
       says != *what))
    __builtin_trap();
  done = true;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::size_t blocks = 4 + (data[0] % 125);
  std::memset(image, 0, sizeof image);
  std::memcpy(image, data + 1, size - 1 < blocks * 512 ? size - 1 : blocks * 512);
  // The parsers on their own, on the first two blocks.
  (void)pt::parse_mbr(std::span<const std::byte>(image, 512), blocks);
  (void)pt::parse_gpt_header(std::span<const std::byte>(image + 512, 512), 1, blocks);
  device d({.block_size = 512, .volatile_cache = false}, std::span(image, blocks * 512), {},
           log_bytes);
  lease s = lease::borrow(scratch_mem);
  bool done = false;
  start_detached(run(d, s, done));
  for (int i = 0; i < 100000 && !done; ++i)
    d.poll();
  if (!done)
    __builtin_trap(); // every read completes: the reader must finish
  return 0;
}
