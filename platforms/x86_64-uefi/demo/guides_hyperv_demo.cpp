// The image code of hyperv's usage guide, booted: hal/hyperv/examples/hyperv_machine.cpp is linked
// into this image (CMakeLists.txt). QEMU has Hyper-V's processor side and its bus, but neither its
// time service nor its disks, so there the diary ends with the first thing that it misses. On a
// real Hyper-V it asks for the time and for the disk at location 1, as the guide does. A machine
// without one keeps its diary on the disk it started from, at location 0. The guide's code writes
// only to a disk whose first bytes are "switched", whichever it is, and `mkvhdx.py --first-bytes
// switched` makes a boot disk that has them.
#include <cstdint>
#include <string_view>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/platform/platform.hpp>

namespace hv = vtr::hyperv;

const char* keep_diary(hv::scsi_address where,
                       void (*say)(std::int64_t now, std::int64_t before)); // the guide's

namespace {

void say(std::int64_t now, std::int64_t before) {
  vtr::platform::print("switched on at %lld, ", static_cast<long long>(now));
  if (before == 0)
    vtr::platform::print("and never before\n");
  else
    vtr::platform::print("and before that at %lld\n", static_cast<long long>(before));
}

} // namespace

int vtr::platform::app_main() noexcept {
  const char* problem = keep_diary({.lun = 1}, &say);
  if (problem && problem == std::string_view(hv::describe(hv::storvsc_error::no_disk))) {
    print("no disk at location 1, so the boot disk\n");
    problem = keep_diary({.lun = 0}, &say);
  }
  if (problem)
    print("no diary: %s\n", problem);
  print("guides hyperv demo ended\n");
  return 0;
}
