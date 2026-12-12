// The platform's core start (decision 0037): the device tree's cpu nodes (each one's reg is
// its MPIDR affinity), started by the tree's enable-method: "spin-table" with its
// cpu-release-addr (the Raspberry Pi firmware's and QEMU's raspi machines'), or "psci"
// (virt, xlnx-zcu102). Each core's memory comes from the memory provider; hal/aarch64
// starts them. In its own file so an image that never starts a core links none of it.
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {
namespace {
struct processor {
  std::uint64_t mpidr = 0, release = 0;
};

// The cpu nodes the platform can start, the boot core's first, at most max_cores: those
// whose method is PSCI (with PSCI in the tree) or a spin table with an 8-byte aligned
// release address.
unsigned processors(processor (&ids)[max_cores]) noexcept {
  ids[0] = {aarch64::this_mpidr(), 0};
  unsigned n = 1;
  const bool psci = info().board.psci;
  if (const auto cpus = tree().find_path("/cpus"))
    cpus->each_child([&](const devicetree::node& c) {
      const auto type = c.find("device_type");
      const auto method = c.find("enable-method");
      const auto reg = c.reg(0);
      if (!type || type->string() != std::string_view("cpu") || !reg || !method ||
          reg->address == ids[0].mpidr)
        return n < max_cores;
      const auto m = method->string();
      if (m == std::string_view("psci") && psci) {
        ids[n++] = {reg->address, 0};
      } else if (m == std::string_view("spin-table")) {
        const auto rel = c.find("cpu-release-addr");
        const std::uint64_t at = rel ? rel->number(0, 2).value_or(0) : 0;
        if (at && !(at & 7))
          ids[n++] = {reg->address, at};
      }
      return n < max_cores;
    });
  return n;
}

void enter(unsigned index, void* arg) noexcept { reinterpret_cast<core_main>(arg)(index); }
} // namespace

unsigned cores() noexcept {
  processor ids[max_cores];
  return processors(ids);
}

unsigned start_cores(unsigned n, core_main main) noexcept {
  processor ids[max_cores];
  const unsigned have = processors(ids);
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
  // Each core's coroutine frames come from its own default-pool state (decision 0040),
  // made before the cores run: a core whose memory is short is not started.
  for (unsigned i = 1; i < n; ++i) {
    if (!alloc::default_pool::prepare_cpu(i)) {
      print("vtr: no memory for core %u's coroutine frames: %u cores started\n", i, i);
      n = i;
      break;
    }
    spec[i - 1] = {ids[i].mpidr, mem->data() + (i - 1) * aarch64::core_memory_bytes,
                   ids[i].release};
  }
  if (n <= 1)
    return 1;
  return 1 + aarch64::start_cores(spec, n - 1, &enter, reinterpret_cast<void*>(main));
}

} // namespace vtr::platform
