// The platform's core start (decision 0037): the APIC ids from the MADT, each core's memory
// from the memory provider, the trampoline page found at boot; hal/x86_64 starts them.
#include <atomic>
#include <vtr/acpi/acpi.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {
namespace {
// Each running core's APIC id by index, for interrupt_core; `running` is published after
// the table is filled (start_cores, on the boot core).
std::uint32_t apic_of[max_cores];
std::atomic<unsigned> running{1};

// The enabled processors' distinct APIC ids, the boot core's first, at most max_cores.
unsigned processor_ids(std::uint32_t (&ids)[max_cores]) noexcept {
  ids[0] = x86_64::this_apic_id();
  acpi::tables t;
  // A single-core build (VTR_MAX_CORES 1) reads no MADT: there is room for no other id.
  if (max_cores == 1 || !info().rsdp || !t.init(info().rsdp))
    return 1;
  return t.processor_ids(ids, ids[0]);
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
  if (max_cores == 1 || n <= 1)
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
  x86_64::core_spec spec[max_cores > 1 ? max_cores - 1 : 1];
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
    spec[i - 1] = {ids[i], mem->data() + (i - 1) * x86_64::core_memory_bytes};
  }
  if (n <= 1)
    return 1;
  const unsigned started =
      x86_64::start_cores(info().low_page, spec, n - 1, &enter, reinterpret_cast<void*>(main));
  apic_of[0] = ids[0];
  for (unsigned i = 0; i + 1 < n; ++i)
    if (spec[i].index)
      apic_of[spec[i].index] = spec[i].apic_id;
  running.store(1 + started, std::memory_order_release);
  return 1 + started;
}

bool interrupt_core(unsigned core, unsigned line) noexcept {
  const unsigned r = running.load(std::memory_order_acquire);
  if (line >= msi_lines || core >= r)
    return false;
  if (r == 1) // only the boot core runs, and it is the caller
    x86_64::self_interrupt(line);
  else
    x86_64::interrupt_apic(apic_of[core], line);
  return true;
}

} // namespace vtr::platform
