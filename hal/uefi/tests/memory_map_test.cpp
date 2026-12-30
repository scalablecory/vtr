// Host tests of the memory-map rules and the firmware console.
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uefi/console.hpp>
#include <vtr/uefi/memory_map.hpp>

using namespace vtr;
using namespace vtr::uefi;

namespace {
// A map with descriptors `stride` bytes apart (firmware pads them; OVMF uses 48).
struct map_builder {
  std::uint64_t stride = 48;
  std::vector<std::byte> bytes;
  map_builder& add(std::uint32_t type, std::uint64_t start, std::uint64_t pages) {
    memory_descriptor d{type, start, 0, pages, 0};
    const std::size_t at = bytes.size();
    bytes.resize(at + stride);
    std::memcpy(bytes.data() + at, &d, sizeof d);
    return *this;
  }
  [[nodiscard]] memory_map map() const { return {bytes.data(), bytes.size(), stride}; }
};
constexpr std::uint64_t mib = 1 << 20, gib = std::uint64_t{1} << 30;
} // namespace

TEST_CASE("uefi: the end of RAM ignores MMIO, reserved and runtime-services ranges") {
  map_builder b;
  b.add(conventional, 0, 0x9f)
      .add(conventional, mib, (gib - mib) >> 12)
      .add(loader_data, gib, 16)
      .add(memory_mapped_io, 0xfe000000ull + 4 * gib, 16)
      .add(reserved, 8 * gib, 16)
      .add(runtime_services_code, 9 * gib, 16);
  const auto s = validate(b.map());
  REQUIRE(s.has_value());
  CHECK_EQ(s->ram_end, gib + 16 * 4096);
  CHECK_EQ(s->conventional_regions, 2u);
  CHECK_EQ(s->conventional_bytes, 0x9f * 4096 + (gib - mib));
}

TEST_CASE("uefi: unusable, persistent and unaccepted memory are not RAM; ACPI memory is") {
  // Phase 7 review: every type but reserved, runtime services and MMIO counted as RAM, so
  // memory with errors (8), NVDIMMs (14) and unaccepted memory (15) were mapped as RAM.
  map_builder b;
  b.add(conventional, mib, 16)
      .add(acpi_nvs, gib, 16)
      .add(unusable, 2 * gib, 16)
      .add(persistent, 3 * gib, 16)
      .add(unaccepted, 5 * gib, 16)
      .add(pal_code, 6 * gib, 16);
  const auto s = validate(b.map());
  REQUIRE(s.has_value());
  CHECK_EQ(s->ram_end, gib + 16 * 4096);
  for (std::uint32_t t : {unusable, persistent, unaccepted, memory_mapped_io, reserved,
                          runtime_services_code, runtime_services_data, pal_code})
    CHECK(!ram_type(t));
  for (std::uint32_t t : {loader_code, loader_data, boot_services_code, boot_services_data,
                          conventional, acpi_reclaim, acpi_nvs})
    CHECK(ram_type(t));
}

TEST_CASE("uefi: the firmware's ranges are those the image maps wherever they are") {
  for (std::uint32_t t :
       {reserved, runtime_services_code, runtime_services_data, acpi_reclaim, acpi_nvs, pal_code})
    CHECK(firmware_type(t));
  for (std::uint32_t t :
       std::initializer_list<std::uint32_t>{loader_code, conventional, unusable, memory_mapped_io,
                                            persistent, unaccepted, 16u, 0x80000000u})
    CHECK(!firmware_type(t));
}

TEST_CASE("uefi: a malformed map or descriptor is refused") {
  map_builder b;
  b.add(conventional, mib, 16);
  auto m = b.map();
  m.desc_size = sizeof(memory_descriptor) - 1;
  CHECK(validate(m).error() == map_error::descriptor_too_small);
  m = b.map();
  m.size -= 1;
  CHECK(validate(m).error() == map_error::partial_descriptor);
  CHECK(validate(map_builder{}.add(conventional, mib, (1ull << 40) + 1).map()).error() ==
        map_error::too_many_pages);
  CHECK(validate(map_builder{}.add(conventional, mib + 1, 1).map()).error() ==
        map_error::unaligned);
  // Ends past 2^64: the sum would wrap to a small end of RAM.
  // Two pages below the top of the address space: two fit (ending exactly at 2^64 counts
  // as wrapping), three do not.
  CHECK(validate(map_builder{}.add(loader_data, ~0xfffull - 4096, 1).map()).has_value());
  CHECK(validate(map_builder{}.add(loader_data, ~0xfffull - 4096, 3).map()).error() ==
        map_error::wraps);
}

TEST_CASE("uefi: each fault of a memory map has a text of its own") {
  CHECK_EQ(testing::error_text_fault(map_error::descriptor_too_small, map_error::overlaps), "");
}

TEST_CASE("uefi: an empty map is valid and has no RAM") {
  const auto s = validate(memory_map{nullptr, 0, sizeof(memory_descriptor)});
  REQUIRE(s.has_value());
  CHECK_EQ(s->ram_end, 0u);
}

TEST_CASE("uefi: regions are cut at 1 MiB and the largest are kept, largest first") {
  map_builder b;
  b.add(conventional, 0, 0x9f)           // below 1 MiB: dropped
      .add(conventional, 0x80000, 0x100) // straddles 1 MiB: the part above is kept
      .add(conventional, 2 * mib, 0x10)
      .add(conventional, 4 * mib, 0x400)
      .add(loader_data, 8 * mib, 0x1000) // not conventional
      .add(conventional, 16 * mib, 0x200)
      .add(conventional, 32 * mib, 0); // empty
  const auto sel = select_conventional<3>(b.map());
  REQUIRE(sel.count == 3);
  CHECK_EQ(sel.regions[0].start, 4 * mib);
  CHECK_EQ(sel.regions[0].pages, 0x400u);
  CHECK_EQ(sel.regions[1].start, 16 * mib);
  CHECK_EQ(sel.regions[2].start, mib);
  CHECK_EQ(sel.regions[2].pages, (0x80000 + 0x100 * 4096 - mib) >> 12);
  CHECK_EQ(sel.unused, 1u); // the 16-page region gave way
}

namespace {
using ranges = std::vector<std::pair<std::uint64_t, std::uint64_t>>; // start, pages
ranges ram_of(const map_builder& b) {
  ranges found;
  each_ram_range(b.map(), [&](const region& r) { found.emplace_back(r.start, r.pages); });
  return found;
}
} // namespace

TEST_CASE("uefi: neighbouring RAM is one range, whatever its types and its order in the map") {
  map_builder b;
  b.add(loader_code, 6 * mib + 0x80 * 4096, 1) // follows the next one, and that the one after it
      .add(boot_services_data, 6 * mib, 0x80)
      .add(conventional, 5 * mib, 0x100)
      .add(conventional, 6 * mib + 0x82 * 4096, 4) // a page is missing before it
      .add(conventional, 0, 2)
      .add(conventional, 7 * mib, 0); // empty
  CHECK(ram_of(b) == ranges({{0, 2}, {5 * mib, 0x181}, {6 * mib + 0x82 * 4096, 4}}));
  CHECK(ram_of(map_builder{}).empty());
}

TEST_CASE("uefi: only the types that are RAM are in its ranges, and a device parts them") {
  // Every type that UEFI 2.10 names (table 7.10), and one that it does not, side by side.
  map_builder b;
  for (std::uint32_t type = 0; type < 17; ++type)
    b.add(type, type * mib, 0x100);
  // 1 to 4 loader and boot services, 7 conventional, 9 and 10 ACPI.
  CHECK(ram_of(b) == ranges({{mib, 0x400}, {7 * mib, 0x100}, {9 * mib, 0x200}}));
}

TEST_CASE("uefi: a descriptor ending exactly at the floor is dropped") {
  map_builder b;
  b.add(conventional, mib - 4096, 1);
  CHECK_EQ(select_conventional<2>(b.map()).count, 0u);
}

namespace {
std::u16string console_text;
unsigned console_calls = 0;
VTR_EFIAPI status capture(simple_text_output*, const char16_t* s) {
  ++console_calls;
  console_text += s;
  return success;
}
} // namespace

TEST_CASE("uefi: overlapping descriptors are refused (the same memory twice)") {
  // Phase 7 review: both regions were selected and given to the provider.
  map_builder b;
  b.add(conventional, 16 * mib, 256).add(conventional, 16 * mib + 4096, 16);
  const auto s = validate(b.map());
  REQUIRE(!s.has_value());
  CHECK(s.error() == map_error::overlaps);
  map_builder c; // any types, and in either order
  c.add(reserved, 32 * mib, 16).add(conventional, 32 * mib - 4096, 2);
  CHECK(!validate(c.map()).has_value());
  map_builder d; // adjacent is fine
  d.add(conventional, 16 * mib, 256).add(loader_data, 16 * mib + 256 * 4096, 16);
  CHECK(validate(d.map()).has_value());
}

TEST_CASE("uefi: regions are cut at the ceiling the platform can map") {
  // Phase 7 review: RAM ending near 2^64 wrapped setup_paging's GiB count; regions above
  // what is mapped must not be given out.
  map_builder b;
  b.add(conventional, 2 * gib, (4 * gib) >> 12)         // 2..6 GiB: cut at 5 GiB
      .add(conventional, 8 * gib, 16)                   // above: dropped
      .add(loader_data, ~std::uint64_t{0} - 0x1fff, 1); // RAM ending at 2^64 - 4 KiB
  const auto s = validate(b.map());
  REQUIRE(s.has_value());
  CHECK_EQ(s->ram_end, ~std::uint64_t{0} - 0xfff);
  const auto sel = select_conventional<4>(b.map(), mib, 5 * gib);
  REQUIRE(sel.count == 1u);
  CHECK_EQ(sel.regions[0].start, 2 * gib);
  CHECK_EQ(sel.regions[0].pages, (3 * gib) >> 12);
}

TEST_CASE("uefi: the firmware console converts newlines and non-ASCII bytes") {
  simple_text_output out{nullptr, &capture};
  firmware_console c(&out);
  console_text.clear();
  c.write("vtr\n\xc3\xa9.");
  CHECK(console_text == u"vtr\r\n??.");
}

TEST_CASE("uefi: long console text goes out in chunks, none lost") {
  simple_text_output out{nullptr, &capture};
  firmware_console c(&out);
  console_text.clear();
  console_calls = 0;
  std::string s;
  for (int i = 0; i < 100; ++i)
    s += "line\n";
  c.write(s);
  std::u16string want;
  for (int i = 0; i < 100; ++i)
    want += u"line\r\n";
  CHECK(console_text == want);
  CHECK(console_calls > 1);
  firmware_console none(nullptr);
  none.write("dropped"); // no protocol: nothing happens
}
