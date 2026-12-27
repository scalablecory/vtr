// Where the image runs, found at boot (decision 0208): the clock and timer (machine.hpp), then
// the network device (found_nic.hpp).
#include <optional>
#include <vtr/core/panic.hpp>
#include <vtr/web_host/found_nic.hpp>
#include <vtr/web_host/hyperv_time.hpp>
#include <vtr/x86_64/local_apic.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::web::uefi_host {
namespace {

// Shared with the hypervisor as long as the image runs.
hyperv::page hypercall_code, reference_page, message_page, event_page;

hyperv_core* found = nullptr; // set by choose_clock

// The host's time, as boot_bus heard it.
constinit hyperv_guest::time_at_boot host_said = std::unexpected("Hyper-V was not asked");

// Whether the CPU has the timer the platform's idle_source sleeps on.
bool cpu_has_timer() noexcept {
  constexpr std::uint32_t needed = x86_64::cpuid1_x2apic | x86_64::cpuid1_tsc_deadline;
  return (x86_64::cpu::cpuid(1).ecx & needed) == needed;
}

vtr::task<void> boot_bus(hyperv_bus& on, hyperv_guest::boot& out, io::cancel_token stop) {
  out = co_await hyperv_guest::bring_up(on.bus, {.vp = on.core.vp}, on.network, &platform::print,
                                        stop);
  host_said =
      co_await hyperv_guest::read_time(detail::loop_executor(), on.bus, on.interrupts, on.core.vp,
                                       hyperv_guest::shared_pages{}, &platform::print, stop);
}

// Runs `work` on the bus and the adapter alone, before there is a stack.
void run_before_stack(hyperv_bus& on, vtr::task<void> work) noexcept {
  exec::run(detail::loop_executor(), std::move(work), on.core.idle, detail::interrupts(), on.bus,
            on.interrupts, on.network.nic);
}

} // namespace

hyperv_core::hyperv_core(const hyperv::features& offered)
    : calls(offered, hypercall_code), clock(offered, reference_page), vp(hyperv::vp_index(offered)),
      synic(offered, message_page, event_page), idle(offered, clock, synic) {
  synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + hyperv_guest::vmbus_line);
}

hyperv_core* on_hyperv() noexcept { return found; }

time::clock_ref choose_clock() noexcept {
  if (const std::optional<hyperv::features> offered = hyperv::discover()) {
    try {
      static hyperv_core core(*offered);
      found = &core;
      // Its reading against the CPU's clock, on which the platform timed its "boot:" line:
      // the console's later times are Hyper-V's.
      const platform::clock cpu;
      const std::int64_t from_cpu_us = (core.clock.now() - cpu.now()).ns / 1000;
      const std::int64_t magnitude = from_cpu_us < 0 ? -from_cpu_us : from_cpu_us;
      platform::print(
          "machine: Hyper-V's clock and timer, reading the CPU's clock %c%lld.%03lld ms\n",
          from_cpu_us < 0 ? '-' : '+', static_cast<long long>(magnitude / 1000),
          static_cast<long long>(magnitude % 1000));
      return time::clock_ref(core.clock);
    } catch (const failure& lacks) {
      platform::print("machine: not all of Hyper-V: %s\n", lacks.what());
    }
  }
  if (!cpu_has_timer())
    vtr::panic("no timer: neither all of Hyper-V's parts nor the x2APIC with TSC-deadline");
  static platform::clock own;
  platform::print("machine: the CPU's clock and timer\n");
  return time::clock_ref(own);
}

std::expected<std::int64_t, std::string_view> time_at_boot() noexcept {
  if (found == nullptr) {
    const auto read = platform::rtc_seconds();
    return read ? std::expected<std::int64_t, std::string_view>(*read)
                : std::unexpected(uefi::describe(read.error()));
  }
  if (!host_said)
    return std::unexpected(host_said.error());
  return host_said->unix_ns_at(found->clock.now()) / 1'000'000'000;
}

started_nic<found_device> found_nic::start(const nic_wiring& wiring) noexcept {
  static found_device device;
  if (hyperv_core* const core = on_hyperv()) {
    static hyperv_bus on(*core, detail::loop_executor());
    io::cancel_source never;
    hyperv_guest::boot end = hyperv_guest::boot::canceled;
    run_before_stack(on, boot_bus(on, end, never.token()));
    if (end == hyperv_guest::boot::netvsc) {
      device.host = &on;
      return {&device, false};
    }
    if (end == hyperv_guest::boot::channel_kept)
      run_before_stack(on, hyperv_guest::reset_after(detail::loop_executor(), &platform::print,
                                                     &platform::reset, never.token()));
  }
  const started_nic<virtio_nic::device> virtio = virtio_nic::start(wiring);
  if (virtio.device == nullptr)
    return {};
  device.virtio = virtio.device;
  return {&device, virtio.link_irq};
}

} // namespace vtr::web::uefi_host
