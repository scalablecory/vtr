// What reading a disk's table costs: the memory of its coroutine frames, and its requests to
// the disk.
#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/allocators/testing/free_blocks.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

namespace partition = vtr::partition;
using vtr::alloc::testing::take_free_blocks;
using disk_type = vtr::block::legacy::memory_device<>;

vtr::task<void> read(disk_type& disk) {
  std::array<std::byte, 512> memory;
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = co_await partition::read_table(disk, buffer);
  if (!table || table->count == 0)
    std::puts("this failed:");
}

void measure(const char* what, std::span<std::byte> image) {
  disk_type disk({.volatile_cache = false}, image, {}, {});
  take_free_blocks();
  vtr::start_detached(read(disk));
  while (disk.poll()) {
  }
  std::printf("%-20s %6zu %8zu\n", what, take_free_blocks(),
              static_cast<std::size_t>(disk.stats().reads));
}

int main() {
  std::vector<std::byte> image(8 << 20);
  std::puts("                     bytes of   reads");
  std::puts("                     frames");

  const partition::mbr_entry mbr{.type = 0x0c, .first = 2048, .count = 8192};
  if (!partition::build_mbr(std::span(image).first(512), {&mbr, 1}, /*disk_signature=*/1))
    return 1;
  measure("an MBR", image);

  using partition::guid;
  const partition::gpt_spec gpt{.type = partition::type_guid::linux_data,
                                .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D02"),
                                .first = 2048,
                                .last = 10239,
                                .name = "data"};
  if (!partition::build_gpt(image, 512, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D00"),
                            {&gpt, 1}))
    return 1;
  measure("a GPT", image);
  std::printf("a table: %zu bytes\n", sizeof(partition::table<>));
}
