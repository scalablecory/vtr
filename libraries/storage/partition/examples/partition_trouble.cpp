// Disks that were damaged, copied to one of another size, or never had a table, and what the
// library says of each.
#include "partition_list.hpp"

#include <array>
#include <cstddef>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>

namespace partition = vtr::partition;
using disk_type = vtr::block::legacy::memory_device<>;
using image_type = std::vector<std::byte>;

image_type good_disk() {
  using partition::guid;
  image_type image(1 << 20); // 2048 blocks
  const std::array parts{partition::gpt_spec{partition::type_guid::linux_data,
                                             guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D21"),
                                             64, 1023, 0, "data"}};
  if (!partition::build_gpt(image, 512, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D20"), parts))
    image.clear();
  return image;
}

void show(const char* what, image_type image, std::uint64_t bad_block = ~std::uint64_t{0}) {
  std::printf("-- %s\n", what);
  disk_type disk({.volatile_cache = false}, image, {}, {});
  disk.fail_reads(bad_block, 1);
  vtr::start_detached(listing::show(disk));
  while (disk.poll()) {
  }
}

int main() {
  const image_type good = good_disk();
  constexpr std::size_t block = 512, last = 2047;

  image_type image = good;
  image[1 * block + 56] ^= std::byte{1}; // one bit of the first copy
  show("a bit changed in the first copy", image);
  image[last * block + 56] ^= std::byte{1};
  show("and one in the second", image);

  image = good;
  image.resize(2 << 20); // the second copy is no longer in the last block
  show("copied to a larger disk", image);
  image[1 * block + 56] ^= std::byte{1};
  show("and then the first copy damaged", image);

  image = good;
  image.resize(512 << 10);
  show("copied to a smaller disk", image);

  image = good;
  std::fill_n(image.begin(), block, std::byte{0});
  show("block 0 erased", image);

  show("a blank disk", image_type(1 << 20));
  show("block 0 cannot be read", good, 0);
  show("the first copy cannot be read", good, 1);
}
