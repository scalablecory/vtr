// Composition root: the M1 web application for a Generation 2 virtual machine on Hyper-V
// (platforms/hyperv-x86_64), an x86_64-uefi image on hal/hyperv: the hypervisor's clock, its
// synthetic timer and interrupts, the VMBus and the devices on it, the network adapter
// (NetVSC) and the boot disk's controller (StorVSC). Nothing here needs what Hyper-V does not
// promise a guest, the x2APIC and the TSC-deadline timer among it.
//
// The image takes the first network device it can have, once, at boot (decision 0207):
// - an adapter on the VMBus is waited for until it runs, and started again whenever the host
//   ends it (hyperv_net.hpp);
// - with no VMBus, or no adapter offered on it, virtio-net on PCI, which QEMU has under its
//   Hyper-V enlightenments and Hyper-V has not;
// - with neither, or not on Hyper-V at all, it says what is missing and finishes with a
//   failure status.
// An adapter offered later is not taken up while virtio-net serves.
//
// Where it cannot recover, the host keeping the adapter's channel or the adapter coming back
// with another address, the image says so, waits (web_app::hyperv::reset_pause) and resets the
// machine. A cause that outlasts the reset makes that a loop, a slow one because of the wait.
// The test image finishes with a failure status instead.
//
// The machine above the device is hyperv_app.hpp, which the simulated twin
// (sim/board_hyperv.hpp) compiles too; this file holds the platform's part.
#include "hyperv_app.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/web_host/virtio_nic.hpp>
#include <vtr/x86_64/x86_64.hpp>

using namespace vtr;

namespace {
namespace app = web_app::hyperv;
namespace uefi_host = web::uefi_host;
using virtio_device = uefi_host::virtio_nic::device;

// Pages from the image's page heap, shared with the host while a device has them.
struct shared_pages {
  lease take(std::size_t pages) noexcept {
    const std::size_t bytes = pages * app::page_bytes;
    void* const start = alloc::pages::allocate(bytes);
    if (start == nullptr)
      return {};
    return lease(
        static_cast<std::byte*>(start), static_cast<std::uint32_t>(bytes),
        [](void* size, std::byte* storage) noexcept {
          alloc::pages::deallocate(storage, reinterpret_cast<std::size_t>(size));
        },
        reinterpret_cast<void*>(bytes));
  }
};
using network_adapter = app::adapter<shared_pages>;
using boot_disk = app::boot_disk<shared_pages>;

// The bus's, the device's and the disk's groups: the adapter's, or virtio-net's once that
// serves.
struct device_counters {
  const hyperv::vmbus* bus;
  const network_adapter* network;
  const boot_disk* disk;
  const virtio_device* virtio = nullptr;
  template <class Emit>
  void operator()(Emit& emit) const {
    if (virtio != nullptr)
      report_virtio(emit);
    else
      network->report(emit);
    disk->report(emit);
    const telemetry::counter v[] = {telemetry::gauge("withheld_pages", bus->withheld_pages()),
                                    {"unexpected", bus->unexpected()}};
    emit("vmbus", std::span<const telemetry::counter>(v));
  }

private:
  // Mirrored in uefi.cpp (report_nic): change both.
  template <class Emit>
  void report_virtio(Emit& emit) const {
    const auto& n = virtio->stats();
    const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                    {"tx_frames", n.tx_frames},
                                    {"tx_full", n.tx_full},
                                    {"rx_short", n.rx_short},
                                    {"bad_used", n.bad_used},
                                    {"notifications", n.notifications},
                                    {"tx_csum_offloaded", n.tx_csum_offloaded},
                                    {"tx_segmented", n.tx_segmented},
                                    {"rx_csum_valid", n.rx_csum_valid},
                                    {"link_changes", n.link_changes},
                                    {"needs_reset", n.needs_reset}};
    emit("virtio", std::span<const telemetry::counter>(v));
  }
};
using composition = app::composition<device_counters>;

// The line of the local APIC that the VMBus interrupts on; virtio-net has 0 and 1.
constexpr unsigned vmbus_line = 9;

// Shared with the hypervisor as long as the image runs.
hyperv::page hypercall_code, reference_page, message_page, event_page;
net::tcp_buffer_pools<> tcp_buffers{native_tcp_rx, native_tcp_tx};
random::generator root_rng(random::key{0, 0});

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }

// What the hypervisor gives, the bus, and the machine on it. The constructor throws
// `invalid_argument`, which names it, when the hypervisor lacks something.
struct guest {
  hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls{offered, hypercall_code};
  hyperv::reference_clock clock{offered, reference_page};
  std::uint32_t vp = hyperv::vp_index(offered);
  hyperv::synic synic{offered, message_page, event_page};
  hyperv::idle_source idle{offered, synic};
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq{ex};
  platform::interrupt_lines lines;
  hyperv::vmbus_interrupts interrupts{synic};
  std::array<hyperv::offer_slot, 32> offers;
  std::array<hyperv::gpadl_slot, 8> gpadls;
  hyperv::vmbus bus{ex, calls, synic, offers, gpadls};
  network_adapter network{ex, bus, interrupts, vp, shared_pages{}, &platform::print};
  boot_disk disk{ex, bus, interrupts, vp, shared_pages{}, &platform::print};
  composition machine{ex,        root_rng, &platform::print, device_counters{&bus, &network, &disk},
                      "Hyper-V", {}};
  app::link_watch<composition, shared_pages> watch{machine, network};
  io::cancel_source stop; // never asked for: the image serves until it ends

  guest() {
    lines.set_sink(&irq);
    synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + vmbus_line);
  }
};

// Every library's counters every 30 s (report.hpp).
struct dump {
  guest* on;
  void operator()() const {
    platform::print("vtr.dump\n");
    on->machine.service->counters(web_app::report::to_sink{to_serial, nullptr});
    platform::print("vtr.uptime_ms %lld\n", static_cast<long long>(on->ex.now().ns / 1'000'000));
  }
};
task<void> dump_counters(guest& on) {
  co_await web_app::report::every(on.ex, time::seconds(30), dump{&on}, on.stop.token());
}

// --- NetVSC ----------------------------------------------------------------------------------

task<void> boot(guest& on, app::boot& out) {
  out =
      co_await app::bring_up(on.bus, {.vp = on.vp}, on.network, &platform::print, on.stop.token());
}

// Why the image cannot go on.
constexpr const char* channel_kept = "the host keeps the network adapter's channel";
constexpr const char* other_address = "the network adapter has another address";

task<void> serve_netvsc(guest& on, const char*& out) {
  on.ex.spawn(dump_counters(on));
  const app::adapter_end end =
      co_await app::serve(on.machine, on.network, on.disk, on.stop.token());
  out = end == app::adapter_end::other_address ? other_address : channel_kept;
}

// Says why, and restarts the machine after a wait; the test image finishes instead. The stack
// may not have been built, and has no link: it is not polled.
int end_of(guest& on, const char* why) {
#ifdef VTR_WEB_APP_TEST_SERVICES
  (void)on;
  platform::print("cannot go on: %s\n", why);
  return 1;
#else
  exec::run(on.ex, app::wait_for_reset(on.ex, &platform::print, why), on.idle, on.irq, on.bus,
            on.interrupts, on.disk.controller, on.disk, on.network.nic);
  platform::reset();
#endif
}

// --- virtio-net ------------------------------------------------------------------------------

task<void> watch_virtio_link(guest& on, virtio_device& nic) {
  for (;;) {
    const auto heard = co_await on.irq.wait(uefi_host::link_line, on.stop.token());
    if (!heard)
      co_return;
    if (const auto up = nic.link_changed())
      on.machine.link_changed(*up);
  }
}

task<void> serve_virtio(guest& on, uefi_host::started_nic<virtio_device> nic) {
  on.ex.spawn(dump_counters(on));
  on.ex.spawn(on.disk.keep(on.stop.token()));
  if (nic.link_irq)
    on.ex.spawn(watch_virtio_link(on, *nic.device));
  on.ex.spawn(on.machine.service->run(on.stop.token()));
  co_await net::receive_loop(*on.machine.st, *nic.device, on.machine.rx_pool, on.stop.token());
}

int run_virtio(guest& on) {
  static platform::clock since_power_on; // for the driver's console line alone
  const auto nic = uefi_host::virtio_nic::start({on.lines, on.machine.rx_pool, since_power_on});
  if (nic.device == nullptr) {
    platform::print("no network device\n");
    return 1;
  }
  on.machine.extra.virtio = nic.device;
  if (!on.machine.build_stack(*nic.device, time::clock_ref(on.clock), tcp_buffers.pools()))
    return 1;
  exec::run(on.ex, serve_virtio(on, nic), on.idle, on.irq, on.bus, on.interrupts,
            on.disk.controller, on.disk, *nic.device, *on.machine.st);
  return 1;
}

int run(guest& on) {
  app::boot booted = app::boot::canceled;
  exec::run(on.ex, boot(on, booted), on.idle, on.irq, on.bus, on.interrupts, on.network.nic);
  if (booted == app::boot::no_adapter)
    return run_virtio(on);
  if (booted == app::boot::channel_kept)
    return end_of(on, channel_kept);
  if (!on.machine.build_stack(on.network.nic, time::clock_ref(on.clock), tcp_buffers.pools()))
    return 1;
  const char* why = channel_kept;
  exec::run(on.ex, serve_netvsc(on, why), on.idle, on.irq, on.bus, on.interrupts,
            on.disk.controller, on.disk, on.network.nic, on.network, *on.machine.st, on.watch);
  return end_of(on, why);
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source\n");
    return 1;
  }
  try {
    static guest on;
    return run(on);
  } catch (const failure& failed) {
    platform::print("hyperv refused: %s\n", failed.what());
    return 1;
  }
}
