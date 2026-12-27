// Untrusted disks: the input is a disk image (512-byte blocks, at most 128 blocks; the
// first byte of the input picks a size bias so headers can claim LBAs past the data). The
// table reader runs over the simulated device; whatever it returns must be inside the disk. Then
// all that a program asks before it erases the disk, and the first steps of a format.
#include <cstdint>
#include <cstring>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/partition/whole_volume.hpp>

using namespace vtr;
namespace pt = vtr::partition;

namespace {
alignas(64) std::byte image[128 * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte scratch_mem[512];
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9

// What a program asks before it erases a disk, and the first steps of a format.
task<void> erase(device& d, lease& s, pt::contents says) {
  const std::uint64_t blocks = d.geometry().block_count;
  const std::span<const std::byte> disk(image, blocks * 512);
  const auto found = co_await pt::find_data(d, s);
  if (!found || (found->what == pt::data_search::data && found->block >= blocks))
    __builtin_trap();
  // So small a disk is read whole: "blank" is each block zeros or ones, but for an empty GPT.
  const auto is_header = [&](std::uint64_t lba) {
    return pt::parse_gpt_header(disk.subspan(lba * 512, 512), lba, blocks).has_value();
  };
  if (found->what == pt::data_search::blank && !is_header(1) && !is_header(blocks - 1))
    for (std::size_t at = 0; at < disk.size(); ++at)
      if (disk[at] != disk[at / 512 * 512] ||
          (disk[at] != std::byte{0} && disk[at] != std::byte{0xff}))
        __builtin_trap();
  const auto mark = co_await pt::find_foreign_mark(d, s);
  if (!mark || (*mark && (*mark)->at + (*mark)->size > disk.size()))
    __builtin_trap();
  const auto whole = co_await pt::is_whole_volume(d, s, says);
  if (!whole || (*whole && !pt::is_volume(says)))
    __builtin_trap();
  // After its first steps a format is known, and no other system finds its disk.
  alignas(64) std::byte block[512];
  const auto begun = co_await pt::begin_format(d, block, pt::format_head{});
  if (!begun)
    __builtin_trap();
  std::memcpy(block, image, sizeof block);
  if (pt::first_block_says(block, blocks) != pt::contents::unfinished_format)
    __builtin_trap();
  const auto left = co_await pt::find_foreign_mark(d, s);
  if (!left || *left)
    __builtin_trap();
}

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
  // first_block_says() knows each table and volume that identify() knows. It may call a FAT
  // volume's first block a table's, and it alone knows the mark of a format.
  std::byte first[512];
  std::memcpy(first, image, sizeof first);
  const auto says = pt::first_block_says(first, d.geometry().block_count);
  const bool is_known = *what == pt::contents::table || pt::is_volume(*what);
  if (says != pt::contents::unfinished_format && says != pt::contents::nothing_known &&
      ((is_known && says != *what && (*what != pt::contents::fat || says != pt::contents::table)) ||
       (says == pt::contents::table && !is_known)))
    __builtin_trap();
  co_await erase(d, s, says);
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
