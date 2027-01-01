// The twin's host for the Raspberry Pi kernel images (rpi.cpp; platforms/rpi-3b and
// platforms/rpi-zero-2w): the image's composition (rpi_app.hpp: its pools, the CDC-ECM
// device, the supervisor on rpi_usb.hpp's path, the stack, DHCP, the app and the link
// watch) over the DWC2 host driver on its register model (vtr/dwc2/testing/sim_dwc2.hpp),
// with the simulated ECM function (usb::testing::ecm_model, shaped like QEMU's usb-net:
// full speed, 64-byte bulk packets). Built with VTR_WEB_APP_BOARD_RPI_3B, the function sits
// on port 3 of a simulated hub (usb::testing::hub_model) on the root port and the image's
// hub driver finds it there, as on the board (the LAN9514's hub) and QEMU's usb-hub; port 1
// holds what a 3B has there, the LAN9514's own Ethernet function (0424:EC00, vendor class:
// hal/lan95xx's model), which the image passes over. With VTR_WEB_APP_BOARD_RPI_ZERO_2W the
// function is on the root port, no hub linked. With VTR_WEB_APP_NIC_LAN95XX (the 3B's
// LAN9514 build) the function is hal/lan95xx's model on the hub's port 1. The 3B twins
// also hold the SD slot: the image's boot read (rpi_sd.hpp) over the SDHCI register model
// (vtr/sdhci/testing/sim_sdhci.hpp) and the card model; not the image's pin routing or
// interrupt binding.
//
// What differs from the image: the controller is serviced on every pass (the image polls
// it on its interrupt and as a run-loop source), DMA goes through dwc2::testing::host_dma
// (no cache maintenance, no dma-ranges window), the platform's power domain, tree and
// frame-allocator counters are not modelled, and the 30 s dump (twin.hpp runs report.hpp's
// loop for every board) writes to no serial line. The USB
// model moves one packet a pass, so the twin's world takes a tenth of its clients here.
// board_rpi.cpp holds the definitions.
#pragma once

#include "../rpi_app.hpp"
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
#include "../rpi_sd.hpp"

#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#endif

#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace m1_sim {
using model_bus = dwc2::testing::sim_dwc2::space::bus_type;
using host_t = dwc2::host<model_bus, dwc2::testing::host_dma>;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
using sd_host_t = sdhci::host<sdhci::bcm2835_emmc<sdhci::testing::sim_sdhci<>::space::bus_type>>;
using sd_reader_t = web_app::rpi::sd_reader<sd_host_t>;
// The SD card's group, as the image's platform_counters adds it (rpi.cpp).
struct sd_counters {
  const sd_reader_t* sd;
  template <class Emit>
  void operator()(Emit& emit) const {
    sd->report(emit);
  }
};
#endif
// The pools take their slabs from the host's refusing pages (host.hpp's twin_pages).
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
using composition = web_app::rpi::composition<host_t, sd_counters, twin_pages>;
#else
using composition = web_app::rpi::composition<host_t, web_app::rpi::no_extra_counters, twin_pages>;
#endif
#if defined(VTR_WEB_APP_NIC_LAN95XX)
inline constexpr std::uint8_t function_port = 1; // the LAN9514's, as on the board
#elif defined(VTR_WEB_APP_BOARD_RPI_3B)
inline constexpr std::uint8_t function_port = 3; // not the first: the image tries each port
#endif
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
// Whether the next app_host's slot holds a card (a test empties it before starting).
extern bool sd_card_inserted;
#endif

// The twin's serial line (what the image would print on its UART).
extern std::string serial;
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));

struct app_host {
  static constexpr bool device_segments = false;
  static constexpr bool brings_up = true;
  static constexpr unsigned client_divisor = 10;
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  static constexpr const char* nic_group = "lan95xx";
  // The LAN95xx device reads the interrupt endpoint every 100 ms (lan95xx.hpp's
  // notify_period) and the supervisor checks the function every 250 ms (recovery.hpp):
  // 12 wakeups a second, as on the CDC-ECM build.
  static constexpr unsigned idle_polls_per_minute = 720;
  // pool.rx.count: the receive pool's one slab, four 2 KiB buffers (paged_buffer_pool's
  // slab_count), in every Pi build below too.
  static constexpr const char* stats_keys[] = {
      "\nlan95xx.halts 0\n",    "\nlan95xx.rx_bad 0\n",   "\nusb_recovery.losses 0\n",
      "\ndwc2.transfers ",      "\ndwc2.port_losses 0\n", "\npool.rx.count 4 gauge\n",
      "\nsd.present 1 gauge\n", "\nsd.blocks_read 8\n",   "\nsd.errors 0\n"};
#else
  static constexpr const char* nic_group = "ecm";
  // The USB path's polls: the ECM device reads the function's interrupt endpoint every
  // 100 ms (cdc_ecm.hpp's notify_period) and the supervisor checks the function every
  // 250 ms (recovery.hpp); they fall together twice a second: 12 wakeups a second.
  static constexpr unsigned idle_polls_per_minute = 720;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  static constexpr const char* stats_keys[] = {
      "\necm.tx_timeouts 0\n",     "\nusb_recovery.losses 0\n",
      "\ndwc2.transfers ",         "\ndwc2.port_losses 0\n",
      "\npool.rx.count 4 gauge\n", "\nsd.present 1 gauge\n",
      "\nsd.blocks_read 8\n",      "\nsd.errors 0\n"};
#else
  static constexpr const char* stats_keys[] = {"\necm.tx_timeouts 0\n", "\nusb_recovery.losses 0\n",
                                               "\ndwc2.transfers ", "\ndwc2.port_losses 0\n",
                                               "\npool.rx.count 4 gauge\n"};
#endif
#endif
  // The twin wakes 10 to 12 times a second: three periods of 2 hours (two flaps) keep
  // `_long` under a minute under the inner loop's parallel load (81 s with 10 hours,
  // 2026-12-13). Under ASan (`sanitized`) three periods of 30 minutes (long_run scales the
  // lease and the think time with them) and half the clients: 8 hours took over 270 s
  // there.
  static constexpr duration long_run_period = sanitized ? minutes(30) : hours(2);
  static constexpr int long_run_periods = 3;
  static constexpr unsigned long_run_clients = sanitized ? 10 : 20;
  // A frame over USB is a bulk transfer: the bridge, the driver servicing the transfer's
  // end, the Ethernet device completing it, the receive loop and the stack, and a reply's
  // bulk OUT transfer the same way back; measured, a client's retransmission into a
  // refusing app costs up to 5 passes (2 on the NIC boards).
  static constexpr unsigned work_per_frame = 6;

  app_host(network& n, std::uint64_t seed);
  ~app_host() {
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
    sdhc.shutdown();
#endif
    hc.shutdown();
  }
  app_host(const app_host&) = delete;
  app_host& operator=(const app_host&) = delete;

#if defined(VTR_WEB_APP_NIC_LAN95XX)
  using function_type = lan95xx::testing::lan95xx_model;          // on the hub's port 1
  static function_type::options function_options() { return {}; } // the EEPROM's address
  static io::mac_address function_mac() { return function_options().eeprom_mac; }
#else
  using function_type = usb::testing::ecm_model;
  static function_type::options function_options() { return {}; } // QEMU's -device mac
  static io::mac_address function_mac() { return function_options().mac; }
#endif

  // The image's first phase (twin.hpp's start), then its stack (rpi.cpp's app_main). On
  // the 3B the first phase also reads the SD card (the image does it after the stack is
  // built, before it serves; nothing between depends on the order).
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  task<void> bring_up();
#else
  task<void> bring_up() { return c.bring_up(); }
#endif
  void build_stack(network& n);

  // The model moves a packet per enabled channel (what the controller does on its own).
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  bool device_step() {
    const bool usb = dev.step(); // both models step every pass: no short circuit
    return sdev.step() || usb;
  }
#else
  bool device_step() { return dev.step(); }
#endif
  // One pass of the image's work: the driver services what halted (the image does this on
  // the core's interrupt), the frames the function took go onto the segment, and the link
  // watch looks at the ECM device's record.
  bool step();
  instant next_deadline() {
    instant due = st ? st->next_deadline() : instant::max();
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
    due = std::min(due, sdhc.next_deadline());
#endif
    return due;
  }
  buffer_pool* pool(resource r) noexcept;
  // Whether `p` (one of pool()'s) may take slabs: a starved pool may not, so it stays
  // empty once the twin holds its buffers.
  void refuse_growth(const buffer_pool* p, bool refuse) noexcept;
  unsigned link_changes() const noexcept { return c.link.events; }

#if defined(VTR_WEB_APP_NIC_LAN95XX)
  // The cable: the PHY's interrupt reports it on the interrupt endpoint.
  void set_link(bool up) { fn.set_cable(up); }
  // The model cannot hold its bulk OUT endpoint (not in the twin's shortages).
  void hold_tx() { VTR_ASSERT(false); }
  void release_tx() {}
#else
  // The function reports the cable (ECM NETWORK_CONNECTION).
  void set_link(bool up) { fn.notify_connection(up); }
  // The function NAKs every bulk OUT packet (review P13BU-12's case): the transmit path
  // stops at the device.
  void hold_tx() { fn.nak_bulk_out = true; }
  void release_tx() { fn.nak_bulk_out = false; }
#endif
  // The function off the bus and back (the cable to it pulled; on the 3B the hub's port
  // loses it, on the Zero 2 W the root port), as the USB loss of review P13BU-11.
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  void unplug_function() { hub_fn.unplug(function_port); }
  void replug_function() { hub_fn.plug(function_port, &fn); }
#else
  void unplug_function() { dev.detach(); }
  void replug_function() { dev.attach(&fn); }
#endif
  bool device_clean() const;
  std::uint64_t gso_pieces() const { return 0; }
  std::uint64_t gso_frames() const { return 0; }

  const io::mac_address mac = function_mac();
  fixed_buffer_pool<2048, 64> bridge_pool;
  sim::packet_port port;
  random::generator rng;
  exec::executor own_ex;
  dwc2::testing::host_dma dma;
  dwc2::testing::sim_dwc2 dev;
  function_type fn;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::testing::hub_model hub_fn{4};
#if !defined(VTR_WEB_APP_NIC_LAN95XX)
  lan95xx::testing::lan95xx_model lan9514_eth; // the board's port 1: no ECM configuration
#endif
#endif
  host_t hc;
  // The pages every pool takes its slabs from (host.hpp), and the request arenas' heap:
  // before the pools, which give their slabs back when destroyed, and the app, whose arena
  // memory gives its spare page back.
  host_pages pages{1};
  host_heap heap{2};
  net::tcp_buffer_pools<twin_pages> tcp_buffers{
      native_tcp_rx, native_tcp_tx, {&pages}}; // before the composition, whose stack leases
  composition c;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  // The SD slot: the card model (an SDSC card of 8192 blocks, as the QEMU test's) on the
  // SDHCI register model, the driver with the tree's base clock and no card detect.
  static sd::testing::card_options card_options() {
    sd::testing::card_options o;
    o.high_capacity = false;
    o.blocks = 8192;
    return o;
  }
  sd::testing::sim_card sc{card_options()};
  sdhci::testing::sim_sdhci<> sdev{sc, {.loses_close_writes = true}};
  sd_host_t sdhc;
  sd_reader_t sd{sdhc, own_ex};
#endif
  // The composition's, under the names the twin's world uses.
  std::optional<native_stack>& st = c.st;
  std::optional<composition::dhcp_client>& dhcp = c.dhcp;
  std::optional<web_app::app<composition::env>>& service = c.a;
  bool& brought_up = c.usb_up;
  bool vouch_all = false;    // ECM vouches for no checksum: unused
  std::uint64_t bridged = 0; // frames from the segment handed to the function
  port_failures port_failed; // the bridge's sends and receives `port` threw for
};

// The app's tasks: the bridge from the segment and the image's serve.
task<void> run_app(app_host& h, io::cancel_token stop);
} // namespace m1_sim
