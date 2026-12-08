// map_mmio over memory already mapped write-back: before, it returned early for any GiB
// already present, so an MMIO range in the low GiBs (OVMF's 32-bit PCI window starts at
// 2 GiB) stayed write-back and relied on the firmware's MTRRs. Its own pages must become
// uncached, and only those.
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  using platform::detail::page_uncached;
  constexpr std::uint64_t window = 0x8000'0000; // GiB 2: mapped write-back at boot
  const bool before = page_uncached(window + 0x1000);
  (void)platform::map_mmio(window + 0x1800, 0x1000); // spans two pages
  const bool first = page_uncached(window + 0x1000), second = page_uncached(window + 0x2000);
  const bool below = page_uncached(window), above = page_uncached(window + 0x3000);
  // A whole GiB not yet mapped still gets one uncached 1 GiB page.
  constexpr std::uint64_t far = 0x10'0000'0000; // 64 GiB
  (void)platform::map_mmio(far, 0x1000);
  const bool far_ok = page_uncached(far) && page_uncached(far + (1ull << 29));
  print("mmio demo: before %d, range %d %d, neighbours %d %d, far %d\n", before, first, second,
        below, above, far_ok);
  const bool ok = !before && first && second && !below && !above && far_ok;
  print(ok ? "mmio demo ok\n" : "mmio demo FAILED\n");
  return ok ? 0 : 1;
}
