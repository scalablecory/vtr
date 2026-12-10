// The platform's core start (decision 0037): the cpu nodes from the device tree (each
// one's reg is its MPIDR affinity; only those started through PSCI), each core's memory
// from the memory provider; hal/aarch64 starts them.
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {
namespace {
// The cpu nodes' MPIDRs, the boot core's first, at most max_cores. The tree was validated
// at boot and its memory (boot-services data) is not reused.
unsigned processor_ids(std::uint64_t (&ids)[max_cores]) noexcept {
  ids[0] = aarch64::this_mpidr();
  unsigned n = 1;
  const auto* dtb = reinterpret_cast<const std::byte*>(info().dtb);
  if (!dtb)
    return n;
  const std::uint32_t total = (std::uint32_t(dtb[4]) << 24) | (std::uint32_t(dtb[5]) << 16) |
                              (std::uint32_t(dtb[6]) << 8) | std::uint32_t(dtb[7]);
  const auto t = devicetree::blob::parse({dtb, total <= (16u << 20) ? total : 0u});
  if (!t)
    return n;
  if (const auto cpus = t->find_path("/cpus"))
    cpus->each_child([&](const devicetree::node& c) {
      const auto type = c.find("device_type");
      const auto method = c.find("enable-method");
      const auto reg = c.reg(0);
      if (type && type->string() == std::string_view("cpu") && reg && reg->address != ids[0] &&
          method && method->string() == std::string_view("psci"))
        ids[n++] = reg->address;
      return n < max_cores;
    });
  return n;
}

void enter(unsigned index, void* arg) noexcept { reinterpret_cast<core_main>(arg)(index); }
} // namespace

unsigned cores() noexcept {
  std::uint64_t ids[max_cores];
  return processor_ids(ids);
}

unsigned start_cores(unsigned n, core_main main) noexcept {
  std::uint64_t ids[max_cores];
  const unsigned have = processor_ids(ids);
  if (n > have)
    n = have;
  if (n <= 1)
    return 1;
  auto mem = memory().allocate((n - 1) * aarch64::core_memory_bytes, 4096);
  if (!mem) {
    print("vtr: no memory for %u more cores\n", n - 1);
    return 1;
  }
  aarch64::core_spec spec[max_cores - 1];
  // Each core's coroutine frames come from its own default-pool state (decision 0040;
  // vtr_cpu_index is this_core(), and cores are numbered 1, 2, ... as they answer). The
  // states are made here, before the cores run: a core whose memory is short is not
  // started, rather than panicking at its first frame.
  for (unsigned i = 1; i < n; ++i) {
    if (!alloc::default_pool::prepare_cpu(i)) {
      print("vtr: no memory for core %u's coroutine frames: %u cores started\n", i, i);
      n = i;
      break;
    }
    spec[i - 1] = {ids[i], mem->data() + (i - 1) * aarch64::core_memory_bytes};
  }
  if (n <= 1)
    return 1;
  return 1 + aarch64::start_cores(spec, n - 1, &enter, reinterpret_cast<void*>(main));
}

} // namespace vtr::platform
