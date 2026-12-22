// The guest's own cost of the per-event paths: reading the time from a valid reference TSC
// page (the real RDTSC), taking a message from a slot, and draining event flags, with a
// controller whose registers are plain memory (a register's exit to the hypervisor is not
// measured).
#include <cstdint>
#include <cstring>
#include <memory>
#include <vtr/bench/bench.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>

namespace hv = vtr::hyperv;

namespace {
struct plain_access {
  static std::uint64_t read(hv::reg) noexcept { return 0; }
  static void write(hv::reg, std::uint64_t) noexcept {}
  static void make_executable(std::uint64_t) noexcept {}
};
constexpr hv::features everything{~std::uint64_t{0}, true};
} // namespace

BENCHMARK("hyperv: reference time, valid page", n) {
  const auto shared = std::make_unique<hv::page>();
  const hv::basic_reference_clock clock(everything, *shared, plain_access{});
  const hv::reference_tsc_page filled{1, 0, 1ull << 56, 0};
  std::memcpy(shared->bytes, &filled, sizeof filled);
  std::int64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += clock.now().ns & 1;
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("hyperv: take a message", n) {
  const auto messages = std::make_unique<hv::page>(), events = std::make_unique<hv::page>();
  hv::basic_synic synic(everything, *messages, *events, plain_access{});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    messages->bytes[2 * hv::message_slot_bytes] = std::byte{1};
    messages->bytes[2 * hv::message_slot_bytes + 4] = std::byte{24};
    sum += synic.take(2)->payload_size;
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("hyperv: take one event of 2048", n) {
  const auto messages = std::make_unique<hv::page>(), events = std::make_unique<hv::page>();
  hv::basic_synic synic(everything, *messages, *events, plain_access{});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    events->bytes[2 * 256 + (i & 255)] = std::byte{1};
    synic.take_events(2, [&](unsigned flag) noexcept { sum += flag; });
  }
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
