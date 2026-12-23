// The twin's host for the Hyper-V image (hyperv.cpp; platforms/hyperv-x86_64): the image's
// composition (hyperv_app.hpp, hyperv_disk.hpp, and the web host's hyperv_adapter.hpp and
// hyperv_boot.hpp) over the bus, the network and the storage driver, on the simulated VMBus
// host with a switch port and a storage controller that holds one disk (hal/hyperv's testing/
// headers).
//
// What differs from the image: the world's clock drives the host and the guest, in place of
// the hypervisor's clock and timer; the bus and the devices are polled on every pass, not
// after an interrupt; the memory shared with the host comes from guest_memory, which reports
// what is released while the host has it; the platform and the other device, virtio-net
// (m1_sim is its twin), are not here.
// board_hyperv.cpp holds the definitions.
#pragma once

#include "../hyperv_app.hpp"

#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>

namespace m1_sim {
namespace hv = vtr::hyperv;
namespace model = vtr::hyperv::testing;

// The adapter's and the disk's memory, refused while `refuse` (hyperv_adapter.hpp's
// `Memory`).
struct shared_pages {
  model::guest_memory* from;
  const bool* refuse;
  lease take(std::size_t pages) noexcept { return *refuse ? lease{} : from->take(pages); }
};
using network_adapter = web_app::hyperv::adapter<shared_pages>;
using boot_disk = web_app::hyperv::boot_disk<shared_pages>;

// The device's and the disk's groups, as the image's counters add them (hyperv.cpp).
struct device_counters {
  const network_adapter* network;
  const boot_disk* disk;
  template <class Emit>
  void operator()(Emit& emit) const {
    network->report(emit);
    disk->report(emit);
  }
};
using composition = web_app::hyperv::composition<device_counters, twin_pages>;

// The twin's console.
extern std::string serial;
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));

struct app_host {
  static constexpr const char* nic_group = "netvsc";
  static constexpr bool device_segments = false;
  static constexpr bool brings_up = true;
  static constexpr unsigned client_divisor = 1;
  // The driver looks for a silent host every quarter of keepalive_idle: every 1.25 s.
  static constexpr unsigned idle_polls_per_minute = 48;
  static constexpr duration long_run_period = sanitized ? hours(2) : hours(12);
  static constexpr int long_run_periods = sanitized ? 3 : 4;
  static constexpr unsigned long_run_clients = sanitized ? 10 : 20;
  static constexpr unsigned work_per_frame = 3; // the bridge, the driver, the stack
  static constexpr const char* stats_keys[] = {
      "\nnetvsc.receive_dropped 0\n", "\nnetvsc.losses 0\n",       "\nnetvsc.unexpected 0\n",
      "\ndisk.present 1 gauge\n",     "\ndisk.blocks 256 gauge\n", "\ndisk.failures 0\n"};

  app_host(network& n, std::uint64_t seed);
  app_host(const app_host&) = delete;
  app_host& operator=(const app_host&) = delete;

  // The image's first phase, then its stack (hyperv.cpp's app_main).
  task<void> bring_up();
  void build_stack(network& n);

  bool device_step() { return false; } // the host acts in its own events (step())
  // One pass: the host's events, the bus and the devices on it as the image's run loop polls
  // them, and the frames the guest sent onto the segment.
  bool step();
  instant next_deadline() {
    const instant bus_next = std::min(bus.next_deadline(), loop.next_event());
    return st ? std::min(st->next_deadline(), bus_next) : bus_next;
  }
  buffer_pool* pool(resource r) noexcept;
  void refuse_growth(const buffer_pool* p, bool refuse) noexcept;
  unsigned link_changes() const noexcept { return machine.link_changes; }

  void set_link(bool up) { port_model.say_link(up); }
  // The host completes no frame: the driver's slots fill.
  void hold_tx() { port_model.hold_sends = true; }
  void release_tx() {
    port_model.hold_sends = false;
    port_model.release_sends();
  }
  // The switch port's end of the channel does nothing any more: it reads nothing and sends
  // nothing, frames included. The bus answers all the same.
  void stall_switch(bool stalled);
  bool device_clean() const;
  std::uint64_t gso_pieces() const { return 0; }
  std::uint64_t gso_frames() const { return 0; }

  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host{hyper, loop};
  model::netvsp port_model{host};
  model::storvsp storage{host};
  model::scsi_disk medium;
  const io::mac_address mac{port_model.mac};
  fixed_buffer_pool<2048, 64> bridge_pool; // the segment's side, not the image's
  sim::packet_port port;
  random::generator rng;
  exec::executor own_ex;

  model::guest_memory memory{host};
  bool refuse_shared = false; // the memory for the adapter and the disk
  std::unique_ptr<std::array<hv::page, 2>> pages_of_synic =
      std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<model::access> synic{hv::features{~std::uint64_t{0}, true}, (*pages_of_synic)[0],
                                       (*pages_of_synic)[1], model::access{&hyper}};
  std::array<hv::offer_slot, 8> offers;
  std::array<hv::gpadl_slot, 8> gpadls;
  hv::vmbus bus;
  hv::vmbus_interrupts interrupts{synic};
  network_adapter net_adapter;
  boot_disk disk;

  // The pages every pool takes its slabs from (host.hpp), and the request arenas' heap:
  // before the pools and the app.
  host_pages pages{1};
  host_heap heap{2};
  net::tcp_buffer_pools<twin_pages> tcp_buffers{native_tcp_rx, native_tcp_tx, {&pages}};
  composition machine;
  web_app::hyperv::link_watch<shared_pages, web_app::hyperv::tell_machine<composition>> watch{
      net_adapter, {&machine}};
  // The composition's, under the names the twin's world uses.
  std::optional<native_stack>& st = machine.st;
  std::optional<composition::dhcp_client>& dhcp = machine.dhcp;
  std::optional<web_app::app<composition::env>>& service = machine.service;
  bool brought_up = false;
  web_app::hyperv::boot booted = web_app::hyperv::boot::canceled;
  // How the adapter's service ended; `started` until it does.
  web_app::hyperv::adapter_end ended = web_app::hyperv::adapter_end::started;
  unsigned resets = 0; // of the machine, which the twin only counts
  bool switch_stalled = false;
  bool vouch_all = false;    // no checksum is vouched for: unused
  std::uint64_t bridged = 0; // frames from the segment handed to the switch port
  port_failures port_failed; // the bridge's sends and receives `port` threw for
};

// The app's tasks: the bridge from the segment and the image's serve.
task<void> run_app(app_host& h, io::cancel_token stop);
} // namespace m1_sim
