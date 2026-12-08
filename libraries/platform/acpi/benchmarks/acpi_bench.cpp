// Boot-time code, measured so a regression (a table walk gone quadratic) shows up.
#include <cstring>
#include <vtr/acpi/acpi.hpp>
#include <vtr/bench/bench.hpp>

namespace {
alignas(8) std::byte phys[2048];
const std::byte* translate(std::uint64_t p, std::size_t len) noexcept {
  return p + len <= sizeof phys ? phys + p : nullptr;
}
template <class T>
void put(std::size_t at, T v) {
  std::memcpy(phys + at, &v, sizeof v);
}
void seal(std::size_t at, std::size_t len, std::size_t field) {
  phys[at + field] = std::byte{0};
  std::uint8_t s = 0;
  for (std::size_t i = 0; i < len; ++i)
    s = static_cast<std::uint8_t>(s + std::to_integer<std::uint8_t>(phys[at + i]));
  phys[at + field] = std::byte(static_cast<std::uint8_t>(-s));
}
// RSDP at 0x10, XSDT at 0x100 with 8 entries (seven filler tables, then the MADT with 16
// processors).
void build() {
  std::memcpy(phys + 0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  seal(0x10, 20, 8);
  seal(0x10, 36, 32);
  std::memcpy(phys + 0x100, "XSDT", 4);
  put<std::uint32_t>(0x100 + 4, 36 + 8 * 8);
  for (unsigned i = 0; i < 7; ++i) {
    const std::size_t at = 0x200 + 0x40 * i;
    std::memcpy(phys + at, "SSDT", 4);
    put<std::uint32_t>(at + 4, 36);
    seal(at, 36, 9);
    put<std::uint64_t>(0x100 + 36 + 8 * i, at);
  }
  put<std::uint64_t>(0x100 + 36 + 8 * 7, 0x400);
  seal(0x100, 36 + 8 * 8, 9);
  const std::uint32_t len = 44 + 8 * 16;
  std::memcpy(phys + 0x400, "APIC", 4);
  put<std::uint32_t>(0x400 + 4, len);
  put<std::uint32_t>(0x400 + 36, 0xfee00000);
  for (std::size_t e = 0x400 + 44; e < 0x400 + len; e += 8) {
    put<std::uint8_t>(e, 0);
    put<std::uint8_t>(e + 1, 8);
    put<std::uint32_t>(e + 4, 1);
  }
  seal(0x400, len, 9);
}
} // namespace

BENCHMARK("acpi: init and read MADT (8 tables, 16 CPUs)", n) {
  build();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::acpi::tables t;
    vtr::bench::do_not_optimize(t.init(0x10, &translate));
    auto m = t.madt();
    vtr::bench::do_not_optimize(m);
  }
}

VTR_BENCH_MAIN
