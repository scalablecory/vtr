// Host tests of the memory-map rules and the firmware console.
#include <cstring>
#include <string>
#include <vector>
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
  CHECK(std::string(describe(map_error::wraps)) == "malformed UEFI memory descriptor");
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

TEST_CASE("uefi: a descriptor ending exactly at the floor is dropped") {
  map_builder b;
  b.add(conventional, mib - 4096, 1);
  CHECK_EQ(select_conventional<2>(b.map()).count, 0u);
}

namespace {
std::u16string console_text;
unsigned console_calls = 0;
__attribute__((ms_abi)) status capture(simple_text_output*, const char16_t* s) {
  ++console_calls;
  console_text += s;
  return success;
}
} // namespace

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
