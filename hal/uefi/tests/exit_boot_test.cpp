#include <vtr/testing/testing.hpp>
#include <vtr/uefi/exit_boot.hpp>

#include <cstring>
#include <vector>

using namespace vtr;
using namespace vtr::uefi;

namespace {
// A firmware whose memory map has `descriptors` entries of 48 bytes, gains one per pool
// allocation, and whose ExitBootServices fails `exit_failures` times, the map gaining
// `growth_after_failure` descriptors each time (the firmware ran timer events meanwhile).
// It records every boot service called after a failed ExitBootServices.
struct fake_firmware {
  static constexpr std::uint64_t dsize = 48;
  std::uint64_t descriptors = 20, key = 1;
  unsigned exit_failures = 0, growth_after_failure = 0;
  unsigned growth_per_allocation = 1; // descriptors each pool allocation adds
  bool exit_failed = false;
  unsigned pool_calls_after_failure = 0, allocations = 0, frees = 0;
  std::vector<std::vector<std::byte>> pool;

  uefi::status get_memory_map(std::uint64_t* size, std::byte* buf, std::uint64_t* k,
                              std::uint64_t* d) {
    const std::uint64_t need = descriptors * dsize;
    *d = dsize;
    if (!buf || *size < need) {
      *size = need;
      return uefi::buffer_too_small;
    }
    std::memset(buf, 0, need);
    *size = need;
    *k = key;
    return uefi::success;
  }
  std::byte* allocate(std::uint64_t bytes) {
    if (exit_failed)
      ++pool_calls_after_failure;
    ++allocations;
    descriptors += growth_per_allocation; // the allocation itself splits a region
    ++key;
    pool.emplace_back(bytes);
    return pool.back().data();
  }
  void free(std::byte*) {
    if (exit_failed)
      ++pool_calls_after_failure;
    ++frees;
    ++key;
  }
  uefi::status exit(std::uint64_t k) {
    if (k == key && exit_failures == 0)
      return uefi::success;
    if (exit_failures > 0)
      --exit_failures;
    exit_failed = true;
    descriptors += growth_after_failure;
    ++key;
    return uefi::invalid_parameter;
  }
};
} // namespace

TEST_CASE("exit-boot: the map is sized once and boot services exit at the first try") {
  fake_firmware fw;
  const auto r = exit_boot_services(fw);
  REQUIRE(r.failure == nullptr);
  CHECK(r.map != nullptr);
  CHECK_EQ(r.allocations, 1u); // the slack covers the descriptor its own allocation adds
  CHECK_EQ(r.size, 21u * fake_firmware::dsize);
}

TEST_CASE("exit-boot: after a failed ExitBootServices no pool service is called") {
  // UEFI 2.10 7.4: after a failed ExitBootServices only GetMemoryMap and ExitBootServices
  // may be called. The retry freed and reallocated the map buffer whenever it was too
  // small, which works on OVMF and may not on real firmware.
  fake_firmware fw;
  fw.exit_failures = 2;
  fw.growth_after_failure = 5; // 10 in all: more than the 8 descriptors of room there were
  const auto r = exit_boot_services(fw);
  REQUIRE(r.failure == nullptr);
  CHECK_EQ(fw.pool_calls_after_failure, 0u);
  CHECK_EQ(r.allocations, 1u);
  CHECK_EQ(r.size, (21u + 10u) * fake_firmware::dsize); // the grown map, in the first buffer
}

TEST_CASE("exit-boot: a map that outgrows the slack after a failure fails loudly") {
  fake_firmware fw;
  fw.exit_failures = 1;
  fw.growth_after_failure = exit_boot_slack_descriptors + 1;
  const auto r = exit_boot_services(fw);
  CHECK(r.failure != nullptr);
  CHECK_EQ(fw.pool_calls_after_failure, 0u);
}

TEST_CASE("exit-boot: ExitBootServices that never succeeds gives up after the bound") {
  fake_firmware fw;
  fw.exit_failures = 1000;
  const auto r = exit_boot_services(fw);
  CHECK(r.failure != nullptr);
  CHECK_EQ(fw.exit_failures, 1000u - exit_boot_attempts);
}

TEST_CASE("exit-boot: a map that outgrows every buffer before the exit gives up") {
  // Phase 7 review: only the exits were bounded; a firmware adding more descriptors per
  // allocation than the slack looped forever.
  fake_firmware fw;
  fw.growth_per_allocation = 100; // more than exit_boot_slack_descriptors
  const auto r = exit_boot_services(fw);
  CHECK(r.failure != nullptr);
  CHECK(r.map == nullptr);
  CHECK_EQ(fw.allocations, exit_boot_allocations);
  CHECK_EQ(fw.frees, exit_boot_allocations); // every buffer given back
}
