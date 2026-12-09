// The platform's core start (decision 0037): the APIC ids from the MADT, each core's memory
// from the memory provider, the trampoline page found at boot; hal/x86_64 starts them.
#include "../../uefi-common/src/frames.hpp"
#include <vtr/acpi/acpi.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {
namespace {
// The enabled processors' APIC ids, the boot core's first, at most max_cores.
unsigned processor_ids(std::uint32_t (&ids)[max_cores]) noexcept {
  ids[0] = x86_64::this_apic_id();
  unsigned n = 1;
  acpi::tables t;
  if (!info().rsdp || !t.init(info().rsdp))
    return n;
  t.for_each_processor([&](std::uint32_t id) {
    if (id != ids[0])
      ids[n++] = id;
    return n < max_cores;
  });
  return n;
}

void enter(unsigned index, void* arg) noexcept { reinterpret_cast<core_main>(arg)(index); }
} // namespace

unsigned cores() noexcept {
  std::uint32_t ids[max_cores];
  return processor_ids(ids);
}

unsigned start_cores(unsigned n, core_main main) noexcept {
  std::uint32_t ids[max_cores];
  const unsigned have = processor_ids(ids);
  if (n > have)
    n = have;
  if (n <= 1)
    return 1;
  if (!info().low_page) {
    print("vtr: no free page below 1 MiB: other cores not started\n");
    return 1;
  }
  // One allocation for all of them: their guard pages then split few page tables.
  auto mem = memory().allocate((n - 1) * x86_64::core_memory_bytes, 4096);
  if (!mem) {
    print("vtr: no memory for %u more cores\n", n - 1);
    return 1;
  }
  x86_64::core_spec spec[max_cores - 1];
  for (unsigned i = 1; i < n; ++i) {
    // Index i goes to the ith core that answers, so every index up to n - 1 gets frames.
    if (!detail::setup_core_frames(i)) {
      print("vtr: no memory for core %u's coroutine frames\n", i);
      return 1;
    }
    spec[i - 1] = {ids[i], mem->data() + (i - 1) * x86_64::core_memory_bytes};
  }
  return 1 +
         x86_64::start_cores(info().low_page, spec, n - 1, &enter, reinterpret_cast<void*>(main));
}

} // namespace vtr::platform
