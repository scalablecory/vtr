// A stranger's disk in a drive over FAT (use_disk.hpp says what has to hold): the input is a
// choice of the disk's size (its first byte) and the start of the disk (blocks of 512 bytes; the
// rest is zero).
//
// The file is in the first directory of a FAT12 or FAT16 volume, which has blocks of its own, so
// that no damaged table can put it into the file's clusters.
#include "use_disk.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/fat/drive.hpp>

namespace {
constexpr std::size_t disk_blocks[2] = {256, 4400}; // for FAT12, and for FAT16
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::drive::fuzzing;
  if (size == 0)
    return 0;
  std::vector<std::byte> media(disk_blocks[data[0] % 2] * block_size);
  std::memcpy(media.data(), data + 1, std::min(size - 1, media.size()));
  use_disk<vtr::fat::drive<device>>(media);
  return 0;
}
