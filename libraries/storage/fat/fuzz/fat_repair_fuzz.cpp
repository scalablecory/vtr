// A repair keeps what the damage did not touch: the input's first byte is the FAT type and the
// options of the second of two repairs, the rest a list of damages to a volume whose files are
// known (`repair_damage.hpp`: the steps, and which files count as untouched). After repair(),
// whether it succeeded or gave up, every such file is on the volume byte for byte. fat_fuzz takes
// whole images, whose files nobody knows.
#include "repair_damage.hpp"

namespace {
// A sound volume and the disk its damaged copies are repaired on.
struct bench {
  explicit bench(vtr::fat::fat_type type)
      : sound(vtr::fat::fuzzing::make_sample(type)), disk(sound.disk_bytes) {}
  vtr::fat::fuzzing::sample sound;
  vtr::fat::fuzzing::image_bytes disk;
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::fat;
  static bench benches[] = {bench(fat_type::fat12), bench(fat_type::fat16), bench(fat_type::fat32)};
  if (size == 0)
    return 0;
  // FAT32's smallest volume has 65525 clusters to look through: one input in eight.
  const unsigned pick = data[0] % 8;
  bench& on = benches[pick < 5 ? 0 : pick < 7 ? 1 : 2];
  fuzzing::image_bytes image = on.sound.image;
  fuzzing::damage(on.sound, {data + 1, size - 1}, image);
  // The plain repair, and in turn the ones with options that keep every file.
  const repair_options ways[] = {{.on_shared = shared_clusters::copy},
                                 {.on_shared = shared_clusters::copy, .keep_tails = true},
                                 {.keep_tails = true}};
  fuzzing::image_bytes again = image;
  if (fuzzing::lost_by_repair(on.sound, image, on.disk) != nullptr ||
      fuzzing::lost_by_repair(on.sound, again, on.disk, &ways[data[0] / 8 % 3]) != nullptr)
    __builtin_trap();
  return 0;
}
