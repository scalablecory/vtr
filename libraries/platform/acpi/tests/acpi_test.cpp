#include <cstring>
#include <vector>
#include <vtr/acpi/acpi.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// Builds tables in one buffer whose "physical" addresses are offsets.
std::vector<std::byte> mem(4096);
const std::byte* translate(std::uint64_t phys, std::size_t len) noexcept {
  return phys + len <= mem.size() ? mem.data() + phys : nullptr;
}
void put(std::size_t at, const void* p, std::size_t n) { std::memcpy(mem.data() + at, p, n); }
template <class T>
void put(std::size_t at, T v) {
  put(at, &v, sizeof v);
}
void fix_checksum(std::size_t at, std::size_t len, std::size_t field) {
  mem[at + field] = std::byte{0};
  std::uint8_t s = 0;
  for (std::size_t i = 0; i < len; ++i)
    s = static_cast<std::uint8_t>(s + std::to_integer<std::uint8_t>(mem[at + i]));
  mem[at + field] = std::byte(static_cast<std::uint8_t>(-s));
}
void header(std::size_t at, const char* sig, std::uint32_t len) {
  put(at, sig, 4);
  put<std::uint32_t>(at + 4, len);
}
} // namespace

TEST_CASE("acpi: RSDP, XSDT, MADT parsing and validation") {
  // RSDP at 0x10
  put(0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  fix_checksum(0x10, 20, 8);
  fix_checksum(0x10, 36, 32);
  // XSDT at 0x100 with two entries: FACP at 0x200, APIC at 0x300
  header(0x100, "XSDT", 36 + 16);
  put<std::uint64_t>(0x100 + 36, 0x200);
  put<std::uint64_t>(0x100 + 44, 0x300);
  fix_checksum(0x100, 52, 9);
  header(0x200, "FACP", 40);
  fix_checksum(0x200, 40, 9);
  // MADT: two enabled LAPICs, one disabled, one IOAPIC
  std::uint32_t len = 44 + 8 * 3 + 12;
  header(0x300, "APIC", len);
  put<std::uint32_t>(0x300 + 36, 0xfee00000);
  put<std::uint32_t>(0x300 + 40, 1);
  std::size_t e = 0x300 + 44;
  for (std::uint32_t flags : {1u, 1u, 0u}) {
    put<std::uint8_t>(e, 0);
    put<std::uint8_t>(e + 1, 8);
    put<std::uint32_t>(e + 4, flags);
    e += 8;
  }
  put<std::uint8_t>(e, 1);
  put<std::uint8_t>(e + 1, 12);
  put<std::uint32_t>(e + 4, 0xfec00000);
  fix_checksum(0x300, len, 9);

  acpi::tables t;
  REQUIRE(t.init(0x10, &translate));
  CHECK_EQ(t.revision(), 2);
  CHECK_EQ(t.find("FACP").size(), 40u);
  CHECK(t.find("MCFG").empty());
  auto m = t.madt();
  CHECK_EQ(m.local_apic_address, 0xfee00000u);
  CHECK_EQ(m.processors, 2u);
  CHECK_EQ(m.io_apic_address, 0xfec00000u);
  CHECK(m.has_8259);

  // Corrupt the FACP: it must no longer be found.
  mem[0x200 + 20] = std::byte{0x55};
  CHECK(t.find("FACP").empty());
  // A bad RSDP checksum is rejected.
  mem[0x10 + 9] = std::byte{0x01};
  acpi::tables t2;
  CHECK(!t2.init(0x10, &translate));
}

TEST_CASE("acpi: enabled processors are enumerated with their APIC ids") {
  put(0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  fix_checksum(0x10, 20, 8);
  fix_checksum(0x10, 36, 32);
  header(0x100, "XSDT", 36 + 8);
  put<std::uint64_t>(0x100 + 36, 0x300);
  fix_checksum(0x100, 44, 9);
  // LAPIC id 0 enabled, LAPIC id 5 online-capable only (not running), an I/O APIC,
  // x2APIC id 300 enabled, x2APIC id 301 disabled, LAPIC id 7 enabled, then a truncated
  // entry that ends the walk before LAPIC id 9.
  std::uint32_t len = 44 + 8 + 8 + 12 + 16 + 16 + 8 + 2 + 8;
  header(0x300, "APIC", len);
  std::size_t e = 0x300 + 44;
  auto lapic = [&](std::uint8_t id, std::uint32_t flags) {
    put<std::uint8_t>(e, 0);
    put<std::uint8_t>(e + 1, 8);
    put<std::uint8_t>(e + 3, id);
    put<std::uint32_t>(e + 4, flags);
    e += 8;
  };
  auto x2apic = [&](std::uint32_t id, std::uint32_t flags) {
    put<std::uint8_t>(e, 9);
    put<std::uint8_t>(e + 1, 16);
    put<std::uint32_t>(e + 4, id);
    put<std::uint32_t>(e + 8, flags);
    e += 16;
  };
  lapic(0, 1);
  lapic(5, 2);
  put<std::uint8_t>(e, 1);
  put<std::uint8_t>(e + 1, 12);
  e += 12;
  x2apic(300, 1);
  x2apic(301, 0);
  lapic(7, 3);
  put<std::uint8_t>(e, 0);
  put<std::uint8_t>(e + 1, 0); // length 0: malformed
  e += 2;
  lapic(9, 1);
  fix_checksum(0x300, len, 9);

  acpi::tables t;
  REQUIRE(t.init(0x10, &translate));
  std::vector<std::uint32_t> ids;
  CHECK_EQ(t.for_each_processor([&](std::uint32_t id) {
    ids.push_back(id);
    return true;
  }),
           3u);
  CHECK(ids == (std::vector<std::uint32_t>{0, 300, 7}));
  ids.clear();
  CHECK_EQ(t.for_each_processor([&](std::uint32_t id) {
    ids.push_back(id);
    return ids.size() < 2;
  }),
           2u);
  CHECK(ids == (std::vector<std::uint32_t>{0, 300}));
}

// M3 review M3A-5: an id listed twice (LAPIC and x2APIC entries, or a repeated entry) is
// one core; the boot core's id leads and is not repeated either.
TEST_CASE("acpi: processor_ids lists each enabled id once, the boot core's first") {
  put(0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  fix_checksum(0x10, 20, 8);
  fix_checksum(0x10, 36, 32);
  header(0x100, "XSDT", 36 + 8);
  put<std::uint64_t>(0x100 + 36, 0x300);
  fix_checksum(0x100, 44, 9);
  const std::uint32_t len = 44 + 8 * 4 + 16 * 2;
  header(0x300, "APIC", len);
  std::size_t e = 0x300 + 44;
  auto lapic = [&](std::uint8_t id) {
    put<std::uint8_t>(e, 0);
    put<std::uint8_t>(e + 1, 8);
    put<std::uint8_t>(e + 3, id);
    put<std::uint32_t>(e + 4, 1);
    e += 8;
  };
  auto x2apic = [&](std::uint32_t id) {
    put<std::uint8_t>(e, 9);
    put<std::uint8_t>(e + 1, 16);
    put<std::uint32_t>(e + 4, id);
    put<std::uint32_t>(e + 8, 1);
    e += 16;
  };
  lapic(1);
  lapic(2);
  x2apic(2); // core 2 again
  lapic(0);  // the boot core, not first in the table
  lapic(2);  // and again
  x2apic(3);
  fix_checksum(0x300, len, 9);
  acpi::tables t;
  REQUIRE(t.init(0x10, &translate));
  std::uint32_t out[8] = {};
  REQUIRE(t.processor_ids(out, 0) == 4u);
  CHECK(std::vector<std::uint32_t>(out, out + 4) == (std::vector<std::uint32_t>{0, 1, 2, 3}));
  std::uint32_t two[2] = {};
  CHECK_EQ(t.processor_ids(two, 0), 2u); // stops when full
  CHECK_EQ(two[1], 1u);
  // Room for the boot core alone: nothing is written past it.
  constexpr std::uint32_t untouched = 0xfeedu;
  std::uint32_t guarded[2] = {untouched, untouched};
  CHECK_EQ(t.processor_ids(std::span(guarded).first(1), 0), 1u);
  CHECK_EQ(guarded[0], 0u);
  CHECK_EQ(guarded[1], untouched);
}

TEST_CASE("acpi: an RSDP length past mapped memory is rejected, not read") {
  std::fill(mem.begin(), mem.end(), std::byte{0});
  const std::size_t at = mem.size() - 40; // the 36-byte RSDP fits; its claimed length does not
  put(at, "RSD PTR ", 8);
  put<std::uint8_t>(at + 15, 2);
  put<std::uint32_t>(at + 20, 4000);
  fix_checksum(at, 20, 8);
  acpi::tables t;
  CHECK(!t.init(at, &translate));
}

TEST_CASE("acpi: the MCFG gives each segment's ECAM window; malformed entries give none") {
  std::fill(mem.begin(), mem.end(), std::byte{0});
  put(0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  fix_checksum(0x10, 20, 8);
  fix_checksum(0x10, 36, 32);
  header(0x100, "XSDT", 36 + 8);
  put<std::uint64_t>(0x100 + 36, 0x200);
  fix_checksum(0x100, 44, 9);
  // Four entries: segment 1 first (so segment 0's is not merely the first), segment 0,
  // a second segment-0 entry (ignored: the first one wins), segment 2 malformed.
  const std::uint32_t len = 44 + 4 * 16;
  header(0x200, "MCFG", len);
  const auto entry = [](std::size_t at, std::uint64_t base, std::uint16_t seg, std::uint8_t first,
                        std::uint8_t last) {
    put<std::uint64_t>(at, base);
    put<std::uint16_t>(at + 8, seg);
    put<std::uint8_t>(at + 10, first);
    put<std::uint8_t>(at + 11, last);
  };
  entry(0x200 + 44, 0xc000'0000, 1, 0, 63);
  entry(0x200 + 60, 0xb000'0000, 0, 0, 255);
  entry(0x200 + 76, 0xd000'0000, 0, 0, 1);
  entry(0x200 + 92, 0xe000'0000, 2, 9, 3); // ends before it starts
  fix_checksum(0x200, len, 9);
  acpi::tables t;
  REQUIRE(t.init(0x10, &translate));
  auto w = t.mcfg();
  CHECK_EQ(w.base, 0xb000'0000u);
  CHECK_EQ(w.first_bus, 0u);
  CHECK_EQ(w.last_bus, 255u);
  w = t.mcfg(1);
  CHECK_EQ(w.base, 0xc000'0000u);
  CHECK_EQ(w.last_bus, 63u);
  CHECK_EQ(t.mcfg(2).base, 0u); // malformed
  CHECK_EQ(t.mcfg(3).base, 0u); // absent
  // A base not on a 1 MiB boundary, and one whose window wraps, are refused.
  entry(0x200 + 60, 0xb000'1000, 0, 0, 255);
  fix_checksum(0x200, len, 9);
  CHECK_EQ(t.mcfg().base, 0u);
  entry(0x200 + 60, 0xffff'ffff'fff0'0000, 0, 0, 1);
  fix_checksum(0x200, len, 9);
  CHECK_EQ(t.mcfg().base, 0u);
  entry(0x200 + 60, 0xffff'ffff'ffe0'0000, 0, 0, 1); // exactly fits
  fix_checksum(0x200, len, 9);
  CHECK_EQ(t.mcfg().base, 0xffff'ffff'ffe0'0000u);
  // A truncated table (its length cuts segment 0's entry short) yields only whole entries.
  header(0x200, "MCFG", 44 + 16 + 8);
  fix_checksum(0x200, 44 + 16 + 8, 9);
  CHECK_EQ(t.mcfg().base, 0u);
  CHECK_EQ(t.mcfg(1).base, 0xc000'0000u);
}

TEST_CASE("acpi: a refused start tells no pointer, a damaged pointer and a damaged list apart") {
  std::fill(mem.begin(), mem.end(), std::byte{0});
  acpi::tables t;
  using refused = std::expected<void, acpi::error>;
  const refused no_pointer = std::unexpected(acpi::error::no_root_pointer);
  const refused bad_pointer = std::unexpected(acpi::error::bad_root_pointer);
  const refused bad_list = std::unexpected(acpi::error::bad_table_list);
  CHECK(t.init(mem.size(), &translate) == no_pointer); // no memory there
  CHECK(t.init(0x10, &translate) == no_pointer);       // no signature
  put(0x10, "RSD PTR ", 8);
  CHECK(t.init(0x10, &translate) == bad_pointer);
  fix_checksum(0x10, 20, 8);
  CHECK(t.init(0x10, &translate) == bad_list); // it points to address 0
  put<std::uint32_t>(0x10 + 16, 0x100);
  fix_checksum(0x10, 20, 8);
  header(0x100, "XSDT", 36); // the list of a newer pointer
  fix_checksum(0x100, 36, 9);
  CHECK(t.init(0x10, &translate) == bad_list);
  header(0x100, "RSDT", 36);
  fix_checksum(0x100, 36, 9);
  CHECK(t.init(0x10, &translate).has_value());
}

TEST_CASE("acpi: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(acpi::error::no_root_pointer, acpi::error::bad_table_list),
           "");
}
