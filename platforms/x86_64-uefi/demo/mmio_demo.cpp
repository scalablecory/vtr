// map_mmio over memory already mapped write-back: before, it returned early for any GiB
// already present, so an MMIO range in the low GiBs (OVMF's 32-bit PCI window starts at
// 2 GiB) stayed write-back and relied on the firmware's MTRRs. Its own pages must become
// uncached, and only those.
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  using platform::detail::page_uncached;
  constexpr std::uint64_t window = 0x8000'0000; // GiB 2: mapped write-back at boot
  const bool before = page_uncached(window + 0x1000);
  (void)platform::map_mmio(phys_addr{window + 0x1800}, 0x1000); // spans two pages
  const bool first = page_uncached(window + 0x1000), second = page_uncached(window + 0x2000);
  const bool below = page_uncached(window), above = page_uncached(window + 0x3000);
  // A large range in a write-back GiB (an ECAM window there is 256 MiB): its whole 2 MiB
  // pages become uncached as they are, so it fits the page-table pool (in 4 KiB pages it
  // would need a table per 2 MiB, 65 here, and be refused); a partial 2 MiB at each end
  // takes 4 KiB pages, and the neighbours stay write-back.
  constexpr std::uint64_t big = window + 0x1000'0000 + 0x3000; // 256 MiB into GiB 2
  constexpr std::uint64_t big_size = (128ull << 20) - 0x2000;
  const bool big_mapped = platform::map_mmio(phys_addr{big}, big_size) != nullptr;
  const bool big_ok = big_mapped && page_uncached(big) && page_uncached(big + (64ull << 20)) &&
                      page_uncached(big + big_size - 1) && !page_uncached(big - 0x1000) &&
                      !page_uncached(big + big_size + 0x1000);
  print("mmio demo: large range %d (mapped %d)\n", big_ok, big_mapped);
  // A whole GiB not yet mapped still gets one uncached 1 GiB page.
  constexpr std::uint64_t far = 0x10'0000'0000; // 64 GiB
  (void)platform::map_mmio(phys_addr{far}, 0x1000);
  const bool far_ok = page_uncached(far) && page_uncached(far + (1ull << 29));
  print("mmio demo: before %d, range %d %d, neighbours %d %d, far %d\n", before, first, second,
        below, above, far_ok);
  // Refused, with nullptr (machine::mmio_mapper): an empty range, a wrapping one, one past
  // the page tables (phase 7 review: these asserted or mapped garbage).
  const bool refused = platform::map_mmio(phys_addr{window}, 0) == nullptr &&
                       platform::map_mmio(phys_addr{~0ull - 0xfff}, 0x2000) == nullptr &&
                       platform::map_mmio(phys_addr{1ull << 50}, 0x1000) == nullptr;
  // A firmware range above both RAM (256 MiB here) and 4 GiB is mapped write-back and can
  // be read (phase 7 review: the RSDP or ResetSystem's code there faulted).
  constexpr std::uint64_t firmware = 0x19'0000'0000; // 100 GiB
  const bool fw_mapped = platform::detail::map_firmware(firmware + 0x3000, 2);
  const std::uint32_t fw_word = *reinterpret_cast<volatile std::uint32_t*>(firmware + 0x3000);
  const bool fw_ok = fw_mapped && !page_uncached(firmware + 0x3000) &&
                     !platform::detail::map_firmware(1ull << 50, 1);
  print("mmio demo: refused %d, firmware range %d (read %x)\n", refused, fw_ok, fw_word);
  // The GiB below 4 GiB is uncached but for the RAM that map_ram is told of. No RAM is there
  // now, and nothing touches these pages: only their entries are looked at. A range of one page,
  // a whole 2 MiB and two pages, whose neighbours on both sides stay uncached; a range that ends
  // at 3 GiB changes nothing there, and one over the end of the GiB stops at 4 GiB.
  constexpr std::uint64_t devices = 0xc000'0000, top = 1ull << 32, half = 0x20'0000;
  x86_64::map_ram(devices - (1ull << 20), 256);
  const bool from_below = page_uncached(devices) && page_uncached(top - 0x1000);
  x86_64::map_ram(devices + half - 0x1000, 1 + 512 + 2);
  const bool ram_ok =
      from_below && page_uncached(devices + half - 0x2000) &&
      !page_uncached(devices + half - 0x1000) && !page_uncached(devices + half) &&
      !page_uncached(devices + 2 * half - 0x1000) && !page_uncached(devices + 2 * half + 0x1000) &&
      page_uncached(devices + 2 * half + 0x2000) && page_uncached(devices + 3 * half);
  x86_64::map_ram(top - 2 * half, 2048);
  const bool top_ok = page_uncached(top - 2 * half - 0x1000) && !page_uncached(top - 0x1000) &&
                      page_uncached(devices);
  // Devices beside that RAM are uncached already, so mapping them takes no table: there are more
  // of them here than tables. One inside what was called RAM becomes uncached by itself.
  bool beside = true;
  for (std::uint64_t i = 8; i < 72; ++i)
    beside =
        beside && platform::map_mmio(phys_addr{devices + i * half + 0x5000}, 0x1000) != nullptr;
  beside = beside && platform::map_mmio(phys_addr{devices + half + 0x5000}, 0x1000) != nullptr &&
           page_uncached(devices + half + 0x5000) && !page_uncached(devices + half + 0x6000);
  print("mmio demo: RAM among devices %d, up to 4 GiB %d, devices beside it %d\n", ram_ok, top_ok,
        beside);
  const bool ok = !before && first && second && !below && !above && big_ok && far_ok && refused &&
                  fw_ok && ram_ok && top_ok && beside;
  print(ok ? "mmio demo ok\n" : "mmio demo FAILED\n");
  return ok ? 0 : 1;
}
