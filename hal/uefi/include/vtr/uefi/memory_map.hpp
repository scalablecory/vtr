// The firmware's memory map (UEFI 2.10 7.2, GetMemoryMap): validation, the end of RAM and
// the conventional regions an image may take after ExitBootServices. Pure functions over
// the descriptors, tested and fuzzed on the host (memory_map_test, memory_map_fuzz).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// A memory map as GetMemoryMap returned it: `size` bytes of descriptors `desc_size` apart
// (desc_size may exceed sizeof(memory_descriptor): later revisions append fields).
struct memory_map {
  const std::byte* base = nullptr;
  std::uint64_t size = 0, desc_size = 0;

  // Calls f(descriptor) for each whole descriptor. Reads by copy: the buffer need not be
  // aligned for memory_descriptor.
  template <class F>
  void each(F&& f) const {
    if (desc_size < sizeof(memory_descriptor))
      return;
    for (std::uint64_t off = 0; off + desc_size <= size; off += desc_size) {
      memory_descriptor d;
      std::memcpy(&d, base + off, sizeof d);
      f(d);
    }
  }
};

enum class map_error {
  descriptor_too_small, // desc_size below sizeof(memory_descriptor)
  partial_descriptor,   // size not a multiple of desc_size
  too_many_pages,       // a descriptor of more than 2^40 pages (4 EiB)
  unaligned,            // a physical start not on a 4 KiB boundary
  wraps,                // a range past the end of the 64-bit address space
  overlaps              // two descriptors share pages (the same memory given out twice)
};
// `why` in words for the person who runs the program: a fault of the firmware each time.
[[nodiscard]] constexpr const char* describe(map_error why) noexcept {
  switch (why) {
  case map_error::descriptor_too_small:
    return "the entries of the UEFI memory map are too small";
  case map_error::partial_descriptor:
    return "the UEFI memory map ends inside an entry";
  case map_error::too_many_pages:
    return "a range in the UEFI memory map is impossibly large";
  case map_error::unaligned:
    return "a range in the UEFI memory map starts inside a page";
  case map_error::wraps:
    return "a range in the UEFI memory map ends past the last address";
  case map_error::overlaps:
    return "two ranges in the UEFI memory map overlap";
  }
  return "unknown error";
}

// RAM the image runs on and maps as such: loader, boot-services, conventional and ACPI
// memory. Not reserved, runtime-services, MMIO or PAL ranges (firmware's), nor unusable
// (errors found in it), persistent (NVDIMM) or unaccepted (confidential VMs) memory.
constexpr bool ram_type(std::uint32_t t) noexcept {
  return t == loader_code || t == loader_data || t == boot_services_code ||
         t == boot_services_data || t == conventional || t == acpi_reclaim || t == acpi_nvs;
}
// Ranges the firmware still uses after ExitBootServices, which the image must map wherever
// they are, above RAM and 4 GiB included: runtime services (ResetSystem), ACPI tables and
// the RSDP (in ACPI or reserved memory), PAL code.
constexpr bool firmware_type(std::uint32_t t) noexcept {
  return t == reserved || t == runtime_services_code || t == runtime_services_data ||
         t == acpi_reclaim || t == acpi_nvs || t == pal_code;
}

struct map_summary {
  std::uint64_t ram_end = 0;            // end of the highest RAM range (ram_type)
  std::uint64_t conventional_bytes = 0; // free memory in all conventional descriptors
  unsigned conventional_regions = 0;
};

// Checks every descriptor; the summary is valid only if all are well formed.
inline std::expected<map_summary, map_error> validate(const memory_map& m) noexcept {
  if (m.desc_size < sizeof(memory_descriptor))
    return std::unexpected(map_error::descriptor_too_small);
  if (m.size % m.desc_size)
    return std::unexpected(map_error::partial_descriptor);
  map_summary s;
  std::expected<map_summary, map_error> r = s;
  m.each([&](const memory_descriptor& d) {
    if (!r)
      return;
    if (d.pages > (1ull << 40)) {
      r = std::unexpected(map_error::too_many_pages);
      return;
    }
    if (d.physical_start & 0xfff) {
      r = std::unexpected(map_error::unaligned);
      return;
    }
    const std::uint64_t bytes = d.pages << 12;
    if (d.physical_start > ~std::uint64_t{0} - bytes) {
      r = std::unexpected(map_error::wraps);
      return;
    }
    if (d.type == conventional) {
      // Saturating: 2^12 descriptors of 2^52 bytes would overflow the sum.
      r->conventional_bytes += bytes;
      if (r->conventional_bytes < bytes)
        r->conventional_bytes = ~std::uint64_t{0};
      ++r->conventional_regions;
    }
    const std::uint64_t end = d.physical_start + bytes;
    if (ram_type(d.type) && d.pages && end > r->ram_end)
      r->ram_end = end;
  });
  if (!r)
    return r;
  // No two descriptors may share a page: overlapping conventional ones would give the
  // same memory out twice. Every pair (maps hold hundreds of descriptors at most; this
  // runs once, at boot).
  bool overlap = false;
  std::uint64_t i = 0;
  m.each([&](const memory_descriptor& a) {
    const std::uint64_t a_end = a.physical_start + (a.pages << 12);
    std::uint64_t j = 0;
    m.each([&](const memory_descriptor& b) {
      if (j++ <= i || overlap || a.pages == 0 || b.pages == 0)
        return;
      const std::uint64_t b_end = b.physical_start + (b.pages << 12);
      if (a.physical_start < b_end && b.physical_start < a_end)
        overlap = true;
    });
    ++i;
  });
  if (overlap)
    return std::unexpected(map_error::overlaps);
  return r;
}

struct region {
  std::uint64_t start = 0, pages = 0;
};
// Calls visit(region) for each range of RAM (ram_type), the lowest first. Neighbours are one
// range, whatever their types and wherever they stand in the map: what is done by the page or by
// a larger unit then sees only the edges that the RAM has. Call on a validated map.
template <class Visit>
void each_ram_range(const memory_map& map, Visit&& visit) {
  for (std::uint64_t from = 0;;) {
    region range;
    map.each([&](const memory_descriptor& d) {
      if (ram_type(d.type) && d.pages != 0 && d.physical_start >= from &&
          (range.pages == 0 || d.physical_start < range.start))
        range = {d.physical_start, d.pages};
    });
    if (range.pages == 0)
      return;
    // Once through a sorted map finds all neighbours, and once more that there are no others.
    for (bool grew = true; grew;) {
      grew = false;
      map.each([&](const memory_descriptor& d) {
        if (ram_type(d.type) && d.pages != 0 &&
            d.physical_start == range.start + (range.pages << 12)) {
          range.pages += d.pages;
          grew = true;
        }
      });
    }
    visit(range);
    from = range.start + (range.pages << 12);
  }
}
// The largest N conventional regions at or above `floor` and below `ceiling` (the parts
// outside are cut off: the ceiling is the memory the platform can map), largest first;
// `unused` counts the regions that did not fit.
template <std::size_t N>
struct region_selection {
  region regions[N]{};
  std::size_t count = 0;
  std::uint64_t unused = 0;
};
// Call on a validated map (validate() returned a summary).
template <std::size_t N>
region_selection<N> select_conventional(const memory_map& m,
                                        std::uint64_t floor = std::uint64_t{1} << 20,
                                        std::uint64_t ceiling = ~std::uint64_t{0}) noexcept {
  static_assert(N > 0);
  region_selection<N> out;
  auto& r = out.regions;
  m.each([&](const memory_descriptor& d) {
    if (d.type != conventional || d.pages == 0)
      return;
    std::uint64_t start = d.physical_start;
    std::uint64_t end = d.physical_start + (d.pages << 12);
    end = end > (ceiling & ~std::uint64_t{0xfff}) ? (ceiling & ~std::uint64_t{0xfff}) : end;
    if (end <= floor || end <= start)
      return;
    start = start < floor ? floor : start;
    const region x{start, (end - start) >> 12};
    if (x.pages == 0)
      return;
    // Keep the largest N, in descending order (insertion sort).
    std::size_t i = out.count < N ? out.count++ : N;
    if (i == N) {
      ++out.unused;
      if (x.pages <= r[N - 1].pages)
        return;
      i = N - 1; // the smallest kept gives way
    }
    for (; i > 0 && r[i - 1].pages < x.pages; --i)
      r[i] = r[i - 1];
    r[i] = x;
  });
  return out;
}

} // namespace vtr::uefi
