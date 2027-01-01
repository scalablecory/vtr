// The network device of an image that finds it at boot (decision 0208), as a NIC type of the
// UEFI host's machine (uefi.hpp):
// - on Hyper-V (machine.hpp's on_hyperv), an adapter offered on the VMBus: NetVSC, waited for
//   until it runs, and started again whenever the host ends it (hyperv_adapter.hpp);
// - else virtio-net on PCI, whose timer and clock are whichever machine.hpp chose.
//
// The choice is made once and costs a packet nothing: the stack calls the device it was given
// through the function pointer every image has, and each device has a run loop of its own.
//
// Where the adapter cannot be recovered (the host keeps its channel) the image says so and
// resets the machine after a minute (decision 0207).
#pragma once

#include <type_traits>
#include <utility>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/asking_idle.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/net/device.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>
#include <vtr/web_host/hyperv_boot.hpp>
#include <vtr/web_host/hyperv_pages.hpp>
#include <vtr/web_host/machine.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/virtio_nic.hpp>

namespace vtr::web::uefi_host {

namespace hyperv_guest = web_host::hyperv_guest;

// The VMBus and the network adapter on it, over `core`. Lives as the image.
struct hyperv_bus {
  using adapter_type = hyperv_guest::adapter<hyperv_guest::shared_pages>;
  hyperv_bus(hyperv_core& hypervisor, exec::executor& ex) noexcept
      : core(hypervisor), interrupts(core.synic), idle(core.idle, interrupts),
        bus(ex, core.calls, core.synic, {}, {}, hyperv_guest::record_pages()),
        network(ex, bus, interrupts, core.vp, {}, &platform::print) {}

  hyperv_core& core;
  hyperv::vmbus_interrupts interrupts;
  hyperv::asking_idle<hyperv::idle_source> idle; // every loop with the adapter sleeps through it
  hyperv::vmbus bus;
  adapter_type network;
};

// What was found: exactly one is set.
struct found_device {
  hyperv_bus* host = nullptr;
  virtio_nic::device* virtio = nullptr;

  [[nodiscard]] io::mac_address mac() const noexcept {
    return host != nullptr ? host->network.nic.mac() : virtio->mac();
  }
  // As net::attach_device, with `Edit` unless it is null.
  template <auto Edit>
  void attach_to(net::stack& st) noexcept {
    if (host != nullptr)
      attach<Edit>(st, host->network.nic);
    else
      attach<Edit>(st, *virtio);
  }

private:
  template <auto Edit, class Device>
  static void attach(net::stack& st, Device& device) noexcept {
    if constexpr (std::is_null_pointer_v<decltype(Edit)>)
      net::attach_device(st, device);
    else
      net::attach_device<Edit>(st, device);
  }
};

// The NIC type, with the two members of one that is found at boot (uefi.hpp).
struct found_nic {
  using device = found_device;

  // The adapter's or virtio-net's console lines, and why there is no adapter; null when there
  // is neither. An adapter whose channel the host keeps resets the machine from here.
  static started_nic<device> start(const nic_wiring& wiring) noexcept;

  // The run loop of `running` (a nic_machine) on what start found; with `Timed`, its idle
  // waits timed into web_host::host_busy_meter (uefi.hpp's run_loop).
  template <bool Timed, class M>
  static void run(M& running, vtr::task<void> serving, io::cancel_source& stop) noexcept {
    if (running.nic.host != nullptr)
      return run_netvsc<Timed>(running, *running.nic.host, std::move(serving), stop);
    if (hyperv_core* const core = on_hyperv())
      return run_virtio<Timed>(running, core->idle, std::move(serving), stop);
    platform::idle_source idle;
    run_virtio<Timed>(running, idle, std::move(serving), stop);
  }

private:
  // A blocking source the loop waits on, held where it lives, as web_host::timed_idle takes
  // one.
  template <class Idle>
  struct idle_at {
    Idle* idle;
    bool poll() noexcept { return idle->poll(); }
    void wait(time::instant deadline) noexcept { idle->wait(deadline); }
  };
  template <class Idle>
  static web_host::timed_idle<idle_at<Idle>> timed(Idle& idle) noexcept {
    return {idle_at<Idle>{&idle}, web_host::host_busy_meter(), detail::stack_clock()};
  }

  // Who hears of the adapter's link: what detail::watch_link tells of virtio-net's.
  template <class M>
  struct tell_machine {
    M* machine;
    bool operator()(bool up, io::mac_address address) const noexcept {
      platform::print("link %s\n", up ? "up" : "down");
      if (up && hyperv_guest::take_address(machine->stack, machine->dhcp, address))
        machine->stack.announce_ipv6();
      machine->dhcp.link_changed(up);
      detail::tell_link(up);
      return true;
    }
  };

  template <class M>
  static vtr::task<void> netvsc_task(M& m, hyperv_bus& on, vtr::task<void> serving,
                                     io::cancel_source& stop) {
    m.ex.spawn(m.dhcp.run(stop.token()));
    m.ex.spawn(hyperv_guest::keep_or_reset(m.ex, on.network, m.stack, detail::rx_buffers(),
                                           &platform::print, &platform::reset, stop.token()));
    co_await std::move(serving);
  }
  template <bool Timed, class M>
  static void run_netvsc(M& m, hyperv_bus& on, vtr::task<void> serving,
                         io::cancel_source& stop) noexcept {
    hyperv_guest::link_watch<hyperv_guest::shared_pages, tell_machine<M>> watch{on.network, {&m}};
    if constexpr (Timed) {
      auto idle = timed(on.idle);
      exec::run(m.ex, netvsc_task(m, on, std::move(serving), stop), idle, detail::interrupts(),
                on.bus, on.interrupts, on.network.nic, on.network, m.stack, watch);
    } else {
      exec::run(m.ex, netvsc_task(m, on, std::move(serving), stop), on.idle, detail::interrupts(),
                on.bus, on.interrupts, on.network.nic, on.network, m.stack, watch);
    }
  }

  template <class M>
  static vtr::task<void> virtio_task(M& m, virtio_nic::device& nic, vtr::task<void> serving,
                                     io::cancel_source& stop) {
    m.ex.spawn(net::receive_loop(m.stack, nic, detail::rx_buffers(), stop.token()));
    m.ex.spawn(m.dhcp.run(stop.token()));
    if (m.link_irq)
      m.ex.spawn(detail::watch_link(nic, m.dhcp, stop.token()));
    co_await std::move(serving);
  }
  template <bool Timed, class M, class Idle>
  static void run_virtio(M& m, Idle& idle, vtr::task<void> serving,
                         io::cancel_source& stop) noexcept {
    virtio_nic::device& nic = *m.nic.virtio;
    if constexpr (Timed) {
      auto timed_wait = timed(idle);
      exec::run(m.ex, virtio_task(m, nic, std::move(serving), stop), timed_wait,
                detail::interrupts(), nic, m.stack);
    } else {
      exec::run(m.ex, virtio_task(m, nic, std::move(serving), stop), idle, detail::interrupts(),
                nic, m.stack);
    }
  }
};

} // namespace vtr::web::uefi_host
