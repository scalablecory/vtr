// Reads a memory map shaped like OVMF's (QEMU q35, 256 MiB) the way the UEFI platform does
// at boot: validate, then pick the conventional regions above 1 MiB.
#include <cstdio>
#include <cstring>
#include <vtr/uefi/memory_map.hpp>

int main() {
  using namespace vtr::uefi;
  const memory_descriptor ds[] = {{conventional, 0, 0, 0x9f, 0},
                                  {reserved, 0x9f000, 0, 0x61, 0},
                                  {conventional, 0x100000, 0, 0x700, 0},
                                  {loader_data, 0x800000, 0, 0x200, 0},
                                  {conventional, 0xa00000, 0, 0xe800, 0},
                                  {runtime_services_code, 0xf200000, 0, 0x80, 0},
                                  {memory_mapped_io, 0xffc00000, 0, 0x400, 0}};
  unsigned char bytes[sizeof ds];
  std::memcpy(bytes, ds, sizeof ds);
  const memory_map m{reinterpret_cast<const std::byte*>(bytes), sizeof bytes, sizeof ds[0]};
  const auto s = validate(m);
  if (!s) {
    std::printf("%s\n", describe(s.error()));
    return 1;
  }
  std::printf("RAM ends at 0x%llx; %u conventional regions, %llu KiB\n",
              static_cast<unsigned long long>(s->ram_end), s->conventional_regions,
              static_cast<unsigned long long>(s->conventional_bytes >> 10));
  const auto sel = select_conventional<4>(m);
  for (std::size_t i = 0; i < sel.count; ++i)
    std::printf("  region at 0x%llx, %llu KiB\n",
                static_cast<unsigned long long>(sel.regions[i].start),
                static_cast<unsigned long long>(sel.regions[i].pages * 4));
  return 0;
}
