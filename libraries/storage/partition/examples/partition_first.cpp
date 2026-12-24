// Makes the image of a disk with three partitions, lists them, scratches the beginning of the
// disk, and lists them again.
#include "partition_list.hpp"

#include <array>
#include <cstddef>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>

namespace partition = vtr::partition;
using disk_type = vtr::block::legacy::memory_device<>;

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (disk.poll()) { // brings each answer of the disk to the task that waits for it
  }
}

int main() {
  // guide: make
  using partition::guid;
  std::vector<std::byte> image(8 << 20); // 16384 blocks of 512 bytes
  const std::array parts{
      partition::gpt_spec{.type = partition::type_guid::efi_system,
                          .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D01"),
                          .first = 2048,
                          .last = 4095,
                          .name = "start"},
      partition::gpt_spec{.type = partition::type_guid::linux_data,
                          .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D02"),
                          .first = 4096,
                          .last = 14335,
                          .name = "system"},
      partition::gpt_spec{.type = partition::type_guid::basic_data,
                          .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D03"),
                          .first = 14336,
                          .last = 16350,
                          .name = "photos"}};
  if (!partition::build_gpt(image, 512, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D00"), parts))
    return 1; // too small for a table, or too many partitions
  // guide: end

  disk_type disk({.volatile_cache = false}, image, {}, {});
  run(disk, listing::show(disk));

  for (std::size_t i = 512; i < 34 * 512; ++i) // a tool wrote something else over the table
    image[i] = std::byte{0x20};
  std::puts("");
  run(disk, listing::show(disk));
}
