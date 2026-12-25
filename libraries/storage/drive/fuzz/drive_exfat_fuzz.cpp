// A damaged disk in a drive over exFAT (use_disk.hpp says what has to hold). A volume of 1 MiB is
// too long for a fuzzer to make one up, so the input is what to do to a sound one: its first byte
// chooses the disk, and each four bytes after it are one damage, at most sixteen.
#include "use_disk.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/partition/crc32.hpp>

namespace {

using namespace vtr;
using namespace vtr::drive::fuzzing;
using drive_type = exfat::drive<device>;

struct disk_image {
  std::vector<std::byte> bytes = std::vector<std::byte>(2048 * block_size);
  std::size_t fat = 0, bitmap = 0, root = 0, cluster = 0; // where they start, and a cluster's size
};

task<void> put(drive_type& drive, std::string file, std::string text) {
  auto& volume = drive.volume();
  auto to = (co_await volume.open(file, {.create = true})).value();
  auto data = lease::borrow(std::as_writable_bytes(std::span(text)));
  data.commit(static_cast<std::uint32_t>(text.size()));
  (co_await volume.write(to, 0, std::move(data))).first.value();
  (co_await volume.sync()).value();
}

// The name of the file that a keep() of `text` puts beside the one at `path`.
std::string beside(std::string_view text) {
  std::array<char, 16> digits;
  std::snprintf(digits.data(), digits.size(), "%08X",
                static_cast<unsigned>(partition::crc32(std::as_bytes(std::span(text)))));
  return std::string(path) + "." + digits.data() + ".new";
}

enum : unsigned { has_file = 1, has_beside = 2, beside_is_broken = 4, is_marked = 8 };

disk_image make(unsigned what) {
  disk_image made;
  device disk({.block_size = block_size, .volatile_cache = false}, made.bytes, {}, {});
  drive_type drive(disk, {.ours = path});
  check(returned(disk, drive.erase_and_format()) && returned(disk, drive.open()));
  const std::string text(700, 'n');
  if ((what & has_file) != 0)
    check(returned(disk, put(drive, path, "old settings\n")));
  check(returned(disk, put(drive, "/a film.mov", std::string(6000, 'f'))));
  if ((what & has_beside) != 0)
    check(returned(disk, put(drive, beside((what & beside_is_broken) != 0 ? "x" : text), text)));
  const exfat::layout at = drive.volume().geometry();
  if ((what & is_marked) != 0)
    drive.forget();
  else
    check(returned(disk, drive.close()));
  const auto byte_of = [&](std::uint32_t cluster) {
    return static_cast<std::size_t>(at.cluster_sector(cluster)) * block_size;
  };
  made.fat = std::size_t{at.fat_offset} * block_size;
  made.root = byte_of(at.root_cluster);
  made.bitmap = byte_of(2); // format() puts it first
  made.cluster = at.cluster_bytes;
  return made;
}

// Makes the checksum of the entry set that has the root's entry `number` right.
void seal(disk_image& disk, std::size_t number) {
  const std::span root(disk.bytes.data() + disk.root, disk.cluster);
  while (number > 0 && root[number * 32] != std::byte{0x85})
    --number;
  const std::size_t bytes = 32 * (std::to_integer<std::size_t>(root[number * 32 + 1]) + 1);
  if (number * 32 + bytes <= root.size())
    store_le16(&root[number * 32 + 2], exfat::set_checksum(root.subspan(number * 32, bytes)));
}

// Makes the checksum of the main boot region right.
void seal_boot(disk_image& disk) {
  std::uint32_t sum = 0;
  for (std::uint32_t sector = 0; sector < 11; ++sector)
    sum = exfat::boot_checksum(sum, std::span(disk.bytes).subspan(sector * block_size, block_size),
                               sector);
  for (std::size_t at = 11 * block_size; at < 12 * block_size; at += 4)
    store_le32(&disk.bytes[at], sum);
}

void damage(disk_image& disk, std::span<const std::uint8_t, 4> step) {
  const std::size_t where = step[1] | std::size_t{step[2]} << 8;
  const auto value = static_cast<std::byte>(step[3]);
  switch (step[0] % 6) {
  case 0: // the root, with a checksum that is right
    disk.bytes[disk.root + where % 1024] = value;
    seal(disk, where % 1024 / 32);
    break;
  case 1: // the root, torn
    disk.bytes[disk.root + where % 1024] = value;
    break;
  case 2: // the table of clusters: the first 64
    disk.bytes[disk.fat + where % 256] = value;
    break;
  case 3: // the map of the clusters in use
    disk.bytes[disk.bitmap + where % 32] = value;
    break;
  case 4: // the boot sector's fields, with a checksum that is right
    disk.bytes[64 + where % 56] = value;
    seal_boot(disk);
    break;
  default: // anything in the regions before the clusters, both boot regions among them
    disk.bytes[where % (24 * block_size)] = value;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  static const std::array<disk_image, 16> sound = [] {
    std::array<disk_image, 16> all;
    for (unsigned what = 0; what < all.size(); ++what)
      all[what] = make(what);
    return all;
  }();
  disk_image disk = sound[data[0] % sound.size()];
  std::span<const std::uint8_t> steps(data + 1, size - 1);
  for (int step = 0; step < 16 && steps.size() >= 4; ++step, steps = steps.subspan(4))
    damage(disk, steps.first<4>());
  use_disk<drive_type>(disk.bytes);
  return 0;
}
