// Says what is on an NVMe drive. This one is a register model with 256 MiB, prepared by main as a
// PC's drive is: a small partition for the firmware, and one with Linux on it.
#include "disk_report.hpp"
#include "nvme_bench.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/partition/build.hpp>

namespace {

vtr::task<void> look(bench<>& on) {
  alignas(4) static std::array<std::byte, 4096> storage; // the drive writes here
  try {
    co_await report(on.disk, vtr::lease::borrow(storage), std::printf);
  } catch (const vtr::failure& failed) {
    std::printf("the drive fails: %s\n", failed.what());
  }
}

bool partition(drive& chip) {
  namespace pt = vtr::partition;
  const auto usable = pt::layout_for(chip.media().size() / 512, 512);
  const std::array<pt::gpt_spec, 2> parts{
      {{pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"), 2048,
        67583, 0, "boot"},
       {pt::type_guid::linux_data, pt::guid::parse("FEDCBA98-7654-3210-FEDC-BA9876543210"), 67584,
        usable.last_usable, 0, "root"}}};
  const auto disk = pt::guid::parse("00000000-0000-0000-0000-0000000000AB");
  return pt::build_gpt(chip.media(), 512, disk, parts);
}

} // namespace

int main() {
  drive chip({.blocks = 524288});
  bench<> on{.chip = chip};
  if (!partition(chip) || !on.start()) {
    std::puts("the drive does not start");
    return 1;
  }
  on.run(look(on));
}
