// A repair keeps what the damage did not touch: the input is a list of damages to a volume
// whose files are known (`repair_damage.hpp`: the steps, and which files count as untouched).
// After repair(), whether it succeeded or gave up, every such file is on the volume byte for
// byte. exfat_fuzz takes whole images, whose files nobody knows.
#include "repair_damage.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::exfat::fuzzing;
  static const sample sound = make_sample();
  image_bytes image = sound.image;
  damage(sound, {data, size}, image);
  if (lost_by_repair(sound, image) != nullptr)
    __builtin_trap();
  return 0;
}
