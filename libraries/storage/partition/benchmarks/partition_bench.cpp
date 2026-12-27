// What reading a partition table costs: a GPT with 128 entries (two used) through the
// simulated device (34 block reads for the primary, 33 for the backup, CRCs over 16 KiB
// each), and the header parser alone.
#include <vtr/bench/bench.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

using namespace vtr;
namespace pt = vtr::partition;

namespace {
alignas(64) std::byte image[4096 * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte scratch_mem[512];
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9

void build() {
  const auto l = pt::layout_for(4096, 512);
  const pt::gpt_spec parts[] = {
      {pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"),
       l.first_usable, 2047, 0, "ESP"},
      {pt::type_guid::linux_data, pt::guid::parse("FEDCBA98-7654-3210-FEDC-BA9876543210"), 2048,
       l.last_usable, 0, "data"}};
  if (!pt::build_gpt(image, 512, pt::guid::parse("00000000-0000-0000-0000-0000000000AB"), parts))
    __builtin_trap();
}
task<void> read_n(device& d, std::uint64_t n) {
  lease s = lease::borrow(scratch_mem);
  for (std::uint64_t i = 0; i < n; ++i) {
    auto t = co_await pt::read_table(d, s);
    bench::do_not_optimize(t);
  }
}
} // namespace

BENCHMARK("partition: read a 128-entry GPT, both headers, through the simulated device", n) {
  build();
  device d({.block_size = 512, .volatile_cache = false}, image, {}, log_bytes);
  start_detached(read_n(d, n));
  while (d.poll()) {
  }
}

BENCHMARK("partition: parse and check one GPT header (CRC over 92 bytes)", n) {
  build();
  for (std::uint64_t i = 0; i < n; ++i) {
    auto h = pt::parse_gpt_header(std::span<const std::byte>(image + 512, 512), 1, 4096);
    bench::do_not_optimize(h);
  }
}

VTR_BENCH_MAIN
