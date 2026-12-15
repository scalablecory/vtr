// UEFI entry on AArch64: the device tree, ExitBootServices, the machine, then the
// application. The firmware rules are hal/uefi's, the CPU's hal/aarch64's, the tree
// reading devicetree's; this file puts them in order and owns the memory provider and the
// system pages.
#include <atomic>
#include <vtr/allocators/pages.hpp>
#include <vtr/arm/pl031.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/uefi/exit_boot.hpp>
#include <vtr/uefi/memory_map.hpp>
#include <vtr/uefi/uefi.hpp>

extern "C" {
using init_fn = void (*)();
extern init_fn __init_array_start[];
extern init_fn __init_array_end[];
extern char __text_start[], __rodata_start[], __data_start[], __image_end[]; // uefi.ld
}

namespace vtr::platform::detail {
namespace {
boot_info boot{};
constinit memory_provider provider;
std::uint64_t regions_unused = 0;
std::atomic<bool> ecam_mapped{false};

// Before the console: the firmware's text output (UTF-16), for a failure to report.
void firmware_say(uefi::system_table* st, const char* s) noexcept {
  char16_t buf[128];
  std::size_t n = 0;
  for (; *s && n + 1 < 128; ++s)
    buf[n++] = static_cast<char16_t>(*s);
  buf[n] = 0;
  if (st && st->con_out)
    st->con_out->output_string(st->con_out, buf);
}

// What the platform needs from the device tree. Every address is checked by setup and
// map_mmio when it is mapped; a missing GIC is fatal there.
struct description {
  aarch64::machine_description m;
  unsigned cpus = 0;
  std::uint64_t ecam = 0, ecam_size = 0;
  pci::host_bridge bridge{};
  unsigned windows_ignored = 0;
  const char* problem = nullptr;
};
description describe(const devicetree::blob& t) noexcept {
  namespace dt = devicetree;
  description d;
  // The console: /chosen stdout-path (up to an options ':'), else the first PL011.
  if (const auto chosen = t.find_path("/chosen"))
    if (const auto p = chosen->find("stdout-path"))
      if (const auto s = p->string()) {
        const auto path = s->substr(0, s->find(':'));
        if (const auto n = t.find_path(path); n && n->compatible("arm,pl011"))
          if (const auto r = n->reg(0))
            d.m.uart = r->address;
      }
  if (!d.m.uart)
    t.each_compatible("arm,pl011", [&](const dt::node& n) {
      if (const auto r = n.reg(0))
        d.m.uart = r->address;
      return d.m.uart == 0;
    });
  // GICv2 and its v2m frame.
  auto gic = [&](const dt::node& n) {
    const auto dist = n.reg(0), cpu = n.reg(1);
    if (dist && cpu) {
      d.m.gicd = dist->address;
      d.m.gicc = cpu->address;
    }
    n.each_child([&](const dt::node& c) {
      if (c.compatible("arm,gic-v2m-frame"))
        if (const auto r = c.reg(0))
          d.m.v2m = r->address;
      return d.m.v2m == 0;
    });
    return false;
  };
  t.each_compatible("arm,cortex-a15-gic", gic);
  if (!d.m.gicd)
    t.each_compatible("arm,gic-400", gic);
  if (!d.m.gicd) {
    bool v3 = false;
    t.each_compatible("arm,gic-v3", [&](const dt::node&) { return !(v3 = true); });
    d.problem = v3 ? "GICv3 is not supported yet (QEMU: -machine virt,gic-version=2)"
                   : "no GICv2 in the device tree";
  }
  // The virtual timer: the third of the timer's four interrupts (secure physical,
  // non-secure physical, virtual, hypervisor), each (type, number, flags); a PPI's
  // interrupt ID is 16 + number.
  t.each_compatible("arm,armv8-timer", [&](const dt::node& n) {
    if (const auto ir = n.find("interrupts"))
      if (const auto num = ir->cell(7); num && *num < 16)
        d.m.timer_ppi = 16 + *num;
    return false;
  });
  // PSCI and its conduit.
  for (const char* c : {"arm,psci-1.0", "arm,psci-0.2"})
    t.each_compatible(c, [&](const dt::node& n) {
      d.m.psci = true;
      const auto method = n.find("method");
      d.m.psci_hvc = !(method && method->string() == std::string_view("smc"));
      return false;
    });
  t.each_compatible("pci-host-ecam-generic", [&](const dt::node& n) {
    if (const auto r = n.reg(0)) {
      d.ecam = r->address;
      d.ecam_size = r->size;
    }
    // Its memory windows (space code 2: 32-bit, 3: 64-bit; 1 is I/O, not used): BARs
    // are translated through them (decision 0039). An entry that is empty or does not fit
    // the table is left out and counted.
    for (std::size_t i = 0;; ++i) {
      const auto w = n.range(i);
      if (!w)
        break;
      const unsigned space = (w->child_hi >> 24) & 3;
      if (space < 2)
        continue;
      if (!d.bridge.add({bus_addr{w->child}, phys_addr{w->parent}, w->size}))
        ++d.windows_ignored;
    }
    return false;
  });
  if (const auto cpus = t.find_path("/cpus"))
    cpus->each_child([&](const dt::node& c) {
      const auto type = c.find("device_type");
      if (type && type->string() == std::string_view("cpu"))
        ++d.cpus;
      return true;
    });
  return d;
}

std::uint64_t validate(const uefi::memory_map& m) noexcept {
  const auto s = uefi::validate(m);
  if (!s)
    panic(uefi::describe(s.error()));
  boot.conventional_bytes = s->conventional_bytes;
  boot.memory_regions = s->conventional_regions;
  return s->ram_end;
}

void setup_memory(const uefi::memory_map& m) noexcept {
  const auto sel = uefi::select_conventional<memory_regions_max>(m, 0, aarch64::max_mapped_ram);
  regions_unused = sel.unused;
  for (std::size_t i = 0; i < sel.count; ++i)
    provider.add({reinterpret_cast<std::byte*>(sel.regions[i].start), sel.regions[i].pages << 12});
  auto h = provider.allocate(heap_bytes, 4096);
  if (!h)
    panic("not enough conventional memory for the heap (heap_bytes)");
  alloc::install_system_pages(*h); // decision 0040: frames and the allocator family
}

std::uint64_t ms_x1000(std::uint64_t ticks) noexcept {
  return aarch64::counter_to_ns(ticks) / 1000;
}
} // namespace
} // namespace vtr::platform::detail

namespace vtr::platform {

const boot_info& info() noexcept { return detail::boot; }
memory_provider& memory() noexcept { return detail::provider; }
[[gnu::weak]] extern const std::size_t heap_bytes = 16u << 20;

config_access pci_config() noexcept {
  const auto& b = detail::boot;
  if (!b.ecam || b.ecam_size < (1u << 20))
    return {};
  const std::uint64_t size = b.ecam_size > (256ull << 20) ? (256ull << 20) : b.ecam_size;
  // Mapped once, by the boot core before other cores start (mapping changes pages): a
  // first call from another core is refused (review P9D-12).
  if (!detail::ecam_mapped.load(std::memory_order_acquire)) {
    if (this_core() != 0)
      panic("pci_config: the first call is the boot core's, before start_cores");
    if (!map_mmio(phys_addr{b.ecam}, size))
      return {};
    detail::ecam_mapped.store(true, std::memory_order_release);
  }
  return {reinterpret_cast<volatile std::uint32_t*>(b.ecam), static_cast<unsigned>(size >> 20)};
}

std::expected<std::int64_t, uefi::rtc_absent> rtc_seconds() noexcept {
  // Found and mapped once, by the boot core before other cores start (mapping changes
  // pages): a first call from another core is refused. 0: no PL031, or none mappable.
  static volatile void* rtc = nullptr;
  static uefi::rtc_absent why = uefi::rtc_absent::no_clock;
  static std::atomic<bool> looked{false};
  if (!looked.load(std::memory_order_acquire)) {
    if (this_core() != 0)
      panic("rtc_seconds: the first call is the boot core's, before start_cores");
    // The tree was checked at boot; AAVMF marks the node disabled (the firmware owns the
    // clock), which does not stop a read here: its runtime services are never called.
    const auto* dtb = reinterpret_cast<const std::byte*>(detail::boot.dtb);
    const std::uint32_t total = (std::uint32_t(dtb[4]) << 24) | (std::uint32_t(dtb[5]) << 16) |
                                (std::uint32_t(dtb[6]) << 8) | std::uint32_t(dtb[7]);
    std::uint64_t base = 0;
    if (const auto tree = devicetree::blob::parse({dtb, total}))
      tree->each_compatible("arm,pl031", [&](const devicetree::node& n) {
        if (const auto r = n.reg(0))
          base = r->address;
        return base == 0;
      });
    if (base != 0) {
      rtc = map_mmio(phys_addr{base}, 0x1000);
      why = rtc != nullptr ? uefi::rtc_absent::no_clock : uefi::rtc_absent::device_error;
    }
    looked.store(true, std::memory_order_release);
  }
  if (rtc == nullptr)
    return std::unexpected(why);
  regs::block<regs::mmio_bus<>> pl031{regs::mmio_bus<>(rtc)};
  const auto seconds = arm::pl031::read_seconds(pl031);
  if (!seconds)
    return std::unexpected(uefi::rtc_absent::no_clock);
  return static_cast<std::int64_t>(*seconds);
}

void print_boot_timing() noexcept {
  const auto& b = detail::boot;
  const auto us = [](std::uint64_t t) {
    return static_cast<unsigned long long>(detail::ms_x1000(t));
  };
  print("boot: firmware %llu.%03llu ms, platform %llu us (exit from boot services %llu us, "
        "setup %llu us), total %llu.%03llu ms\n",
        us(b.counter_entry) / 1000, us(b.counter_entry) % 1000,
        us(b.counter_ready - b.counter_entry), us(b.counter_exit_boot - b.counter_entry),
        us(b.counter_ready - b.counter_exit_boot), us(b.counter_ready) / 1000,
        us(b.counter_ready) % 1000);
}

[[noreturn]] void finish(int status) noexcept {
  cpu::irq_disable();
  const auto irqs = aarch64::interrupts_taken();
  print("vtr: finished with status %d (timer irqs %llu, device irqs %llu)\n", status,
        static_cast<unsigned long long>(irqs.timer), static_cast<unsigned long long>(irqs.device));
  aarch64::semihosting_exit(status == 0 ? 33 : 35);
  aarch64::system_off();
  for (;;)
    cpu::wfi();
}

} // namespace vtr::platform

using namespace vtr::platform;

namespace {
[[noreturn]] void run_main(void* arg) noexcept {
  const auto& m = *static_cast<const vtr::uefi::memory_map*>(arg);
  detail::setup_memory(m);
  for (auto* f = __init_array_start; f != __init_array_end; ++f)
    (*f)();
  const auto& b = detail::boot;
  print(
      "vtr: counter %llu kHz, %llu MiB conventional memory in %u regions, %u cpu(s), dtb 0x%llx\n",
      static_cast<unsigned long long>(counter_hz() / 1000),
      static_cast<unsigned long long>(b.conventional_bytes >> 20), b.memory_regions, b.cpus,
      static_cast<unsigned long long>(b.dtb));
  print("vtr: memory: %zu regions, %llu MiB, heap %llu KiB\n", memory().regions(),
        static_cast<unsigned long long>(memory().capacity() >> 20),
        static_cast<unsigned long long>(heap_bytes >> 10));
  if (detail::regions_unused)
    print("vtr: warning: %llu conventional regions past the first %zu not used\n",
          static_cast<unsigned long long>(detail::regions_unused), memory_regions_max);
  detail::boot.counter_ready = cpu::counter();
  cpu::irq_enable();
  finish(app_main());
}
} // namespace

extern "C" std::uint64_t efi_main(void* image, vtr::uefi::system_table* st) {
  namespace uefi = vtr::uefi;
  namespace a64 = vtr::aarch64;
  detail::boot.counter_entry = cpu::counter();
  detail::boot.dtb = uefi::find_dtb(*st);
  if (!detail::boot.dtb) {
    detail::firmware_say(st, "vtr: the firmware published no device tree (QEMU: -machine "
                             "virt,acpi=off)\r\n");
    return uefi::invalid_parameter;
  }
  // The tree's size is in its header (the firmware may have grown it past what QEMU
  // made); parse checks every block against it. Trees past 16 MiB are refused.
  const auto* dtb = reinterpret_cast<const std::byte*>(detail::boot.dtb);
  const std::uint32_t total = (std::uint32_t(dtb[4]) << 24) | (std::uint32_t(dtb[5]) << 16) |
                              (std::uint32_t(dtb[6]) << 8) | std::uint32_t(dtb[7]);
  const auto parsed = vtr::devicetree::blob::parse({dtb, total <= (16u << 20) ? total : 0u});
  if (!parsed) {
    detail::firmware_say(st, "vtr: ");
    detail::firmware_say(st, vtr::devicetree::describe(parsed.error()).data());
    detail::firmware_say(st, "\r\n");
    return uefi::invalid_parameter;
  }
  const auto d = detail::describe(*parsed);
  a64::console_init(d.m.uart);
  print("\nvtr: AArch64 UEFI platform (EL%u)\n", cpu::current_el());
  if (d.problem)
    vtr::panic(d.problem);
  if (cpu::current_el() != 1)
    vtr::panic("the image must start at EL1");
  detail::boot.cpus = d.cpus;
  detail::boot.ecam = d.ecam;
  detail::boot.ecam_size = d.ecam_size;
  detail::boot.pci_bridge = d.bridge;
  detail::boot.pci_windows_ignored = d.windows_ignored;
  a64::init_counter();

  uefi::boot_firmware fw{st->boot, image};
  const uefi::exit_boot_result exited = uefi::exit_boot_services(fw);
  if (exited.failure)
    vtr::panic(exited.failure);
  detail::boot.memory_map_allocations = exited.allocations;
  // Stays readable after the stack switch: boot-services memory is mapped and not reused.
  const uefi::memory_map m{exited.map, exited.size, exited.desc_size};
  cpu::irq_disable();
  detail::boot.counter_exit_boot = cpu::counter();

  (void)detail::validate(m);
  // Every RAM region, the firmware's included: the image is still on the firmware's stack
  // and reads the map from boot-services memory.
  m.each([](const uefi::memory_descriptor& r) {
    if (uefi::ram_type(r.type) && !a64::map_ram(r.physical_start, r.pages))
      vtr::panic("RAM beyond the page tables");
  });
  a64::setup(d.m, {reinterpret_cast<std::uint64_t>(__text_start),
                   reinterpret_cast<std::uint64_t>(__rodata_start),
                   reinterpret_cast<std::uint64_t>(__data_start),
                   reinterpret_cast<std::uint64_t>(__image_end)});
  a64::run_on_main_stack(&run_main, const_cast<uefi::memory_map*>(&m));
}
