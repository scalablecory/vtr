// The memory map comes from firmware: validated before use, and selection runs only on a
// validated map. Input: one byte of descriptor size (offset from 40), then the map.
#include <cstddef>
#include <cstdint>
#include <vtr/uefi/memory_map.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  const vtr::uefi::memory_map m{reinterpret_cast<const std::byte*>(data + 1), size - 1,
                                std::uint64_t{40} + data[0] % 32};
  const auto s = vtr::uefi::validate(m);
  if (!s)
    return 0;
  const auto sel = vtr::uefi::select_conventional<4>(m);
  std::uint64_t pages = 0;
  for (std::size_t i = 0; i < sel.count; ++i) {
    if (i > 0 && sel.regions[i].pages > sel.regions[i - 1].pages)
      __builtin_trap(); // not largest first
    if (sel.regions[i].start < (1u << 20) || sel.regions[i].pages == 0)
      __builtin_trap();
    pages += sel.regions[i].pages;
  }
  if (s->conventional_bytes != ~std::uint64_t{0} && (pages << 12) > s->conventional_bytes)
    __builtin_trap(); // selected more than exists
  std::uint64_t ram = 0, named = 0, end = 0;
  m.each([&](const vtr::uefi::memory_descriptor& d) {
    ram += vtr::uefi::ram_type(d.type) ? d.pages : 0;
  });
  bool some = false;
  vtr::uefi::each_ram_range(m, [&](const vtr::uefi::region& r) {
    if (r.pages == 0 || (some && r.start <= end))
      __builtin_trap(); // empty, out of order, or a neighbour of the last
    some = true;
    named += r.pages;
    end = r.start + (r.pages << 12);
  });
  if (named != ram || end != s->ram_end)
    __builtin_trap(); // not all RAM, or more
  return 0;
}
