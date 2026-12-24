// The image code of hyperv's usage guide, booted: hal/hyperv/examples/hyperv_machine.cpp is linked
// into this image (CMakeLists.txt). QEMU has Hyper-V's processor side and its bus, but neither its
// time service nor its disks, so there the diary ends with the first thing that it misses. On a
// real Hyper-V it asks for the time and for the disk at unit 1. It writes only to a disk whose
// first bytes are "switched".
#include <cstdint>
#include <vtr/platform/platform.hpp>

const char* keep_diary(void (*say)(std::int64_t now, std::int64_t before)); // the guide's

namespace {

void say(std::int64_t now, std::int64_t before) {
  vtr::platform::print("switched on at %lld, and before that at %lld\n",
                       static_cast<long long>(now), static_cast<long long>(before));
}

} // namespace

int vtr::platform::app_main() noexcept {
  if (const char* problem = keep_diary(&say))
    print("no diary: %s\n", problem);
  print("guides hyperv demo ended\n");
  return 0;
}
