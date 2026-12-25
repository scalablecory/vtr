// An xHCI (eXtensible Host Controller Interface 1.2) host controller driver: QEMU's
// qemu-xhci, and on hardware the Pi 4's VL805 and the Pi 5's RP1 controllers. A
// usb::host_controller (vtr/usb/host.hpp, decision 0070) over a register bus (the
// controller's BAR) and a coherent DMA domain, with each root port a usb::root_hub
// (root_port() and port_view below), so the USB core's enumeration, hub driver and class
// drivers run over it unchanged (decision 0091).
//
// The USB core addresses devices the USB 2 way (a device answers at address 0 after its
// port's reset; the host sends SET_ADDRESS), and an xHC does that itself (Address Device).
// The driver maps one onto the other:
//  - a root port's reset (set_port_reset) or a hub port's (a SET_FEATURE(PORT_RESET) the
//    driver sees go to a hub) names where the next device at address 0 is: its root port,
//    route string and transaction translator. The first transfer to address 0 enables a
//    slot for it (Enable Slot, Address Device with BSR=1: the Default state). There is one
//    device at address 0 at a time: a reset of another port, asked for, takes the place of
//    one that got no address, whose slot is disabled and whose USB 2 root port is too. A
//    hub's port reset that fails leaves none, and a transfer to address 0 then fails with
//    not_connected;
//  - SET_ADDRESS(a) to address 0 is not sent: it becomes Address Device with BSR=0 (the
//    controller sends its own SET_ADDRESS), and USB address a then names that slot;
//  - a pipe's endpoint is configured (Configure Endpoint) the first time it is used, and
//    again when its type, packet size or interval changed, or the device reset the
//    endpoint's data toggle: a successful SET_CONFIGURATION, SET_INTERFACE (the endpoints
//    of that interface, from the configuration descriptors the device returned) or
//    CLEAR_FEATURE(ENDPOINT_HALT) marks the endpoints it reset stale, and a stale one is
//    dropped and added (the controller's sequence state back to DATA0) before its next use.
//    A transfer that such an endpoint runs is stopped before the request is sent and goes
//    back on the ring after it, on the endpoint as it then is: data that came in between
//    would leave the two toggles apart, and the next packet would be lost. One that had
//    moved part of its data ends with io_failure instead. A transfer submitted meanwhile
//    waits;
//  - a control endpoint's maximum packet size changed after addressing is Evaluate Context;
//  - a successful GET_DESCRIPTOR(hub) marks the slot a hub (Configure Endpoint: Hub,
//    Number of Ports, TT Think Time, MTT from the device descriptor's protocol) before the
//    transfer completes; SET_CONFIGURATION drops the endpoints of the old configuration.
// The pipe's `toggle` is not used: the controller keeps the data toggles.
//
// Transfers: one TD per endpoint at a time (the core runs one transfer per pipe), on a
// ring of `ring_trbs` TRBs ending in a link TRB. Each TRB covers at most 64 KiB and never
// crosses a 64 KiB line; data TRBs interrupt on a short packet. The first TRB's cycle bit
// is written last, so the controller sees the TD whole. A transfer event is matched to the
// TD by its TRB pointer (and slot and endpoint IDs); one that names no TRB of the running
// TD (a stale or forged event) is counted in stray_events and ignored.
//
// Errors: STALL completes with unsupported, babble with message_too_long, a transaction
// or split error with io_failure. A halted endpoint is reset (Reset Endpoint: TSP clear
// after a STALL, since the device restarts at DATA0 when its halt is cleared; set after a
// transaction error or babble, which did not change the device's toggle) and its ring
// moved past the TD (Set TR Dequeue Pointer) before the transfer completes, so the next
// transfer starts clean. Other errors stop the endpoint first. A recovery command that
// fails leaves the endpoint stale (dropped and added before its next use).
//
// Cancellation is Stop Endpoint, then Set TR Dequeue Pointer past the TD; the transfer completes
// with canceled only after the stop, when the controller no longer touches its buffer (one that
// completed first delivers its data). A transfer not yet on a ring completes at once. Port loss (a
// root port that disconnects, though another device be there by now, or is disabled, a hub port
// reset or disabled, a root port reset) dooms the slots below it: Disable Slot, after which their
// transfers complete with not_connected. A command that does not complete within `command_limit` (5
// s), or a host system or controller error, halts the controller (it does no DMA once halted) and
// fails every transfer with closed.
//
// A failed command that was to stop DMA. The buffers go back only on an answer that says
// the controller is done with them; any other code halts the controller, like a command
// that never completes, since the driver cannot tell what it still does:
//  - Disable Slot: Success, or Slot Not Enabled (the slot runs nothing);
//  - Stop Endpoint: Success, or Slot or Endpoint Not Enabled (there is no such endpoint).
//    Context State depends on the endpoint's context and the TD's events. Halted and Error
//    end the TD; Stopped does once an event has shown that the endpoint ran after the TD's
//    doorbell. Otherwise the endpoint may be about to start (some controllers do so
//    milliseconds after the doorbell, their context still saying Stopped), so Stop
//    Endpoint is sent again every `stop_recheck`; after `stop_limit` the controller is
//    halted. The transfer keeps its buffer, uncompleted, meanwhile, and other endpoints go
//    on. The README's table names the source of each row.
//
// Quarantine. The controller has stopped when USBSTS.HCHalted reads 1: it has finished its
// transactions, and on PCI Express that read passes no write the controller made before.
// When it does not within `halt_limit` after Run/Stop is cleared, memory may still be
// written, so nothing the controller was given is given back: a transfer whose buffer is
// mapped completes as `closed` with no lease, wedged() is true, and the leases, the rings
// and the contexts stay as they are, still mapped. Transfers that had not reached a ring,
// or are submitted meanwhile, complete as `closed` with their leases at the next poll().
// Nobody has to ask for the release: poll() looks again, next_due() is at most
// `wedged_recheck` away, and once the controller has halted the leases go back to their
// owners and init() brings it up again, for the devices to be enumerated anew. Until then
// init() refuses with `halt_timeout`.
//
// Destroying the driver halts the controller (a bounded wait). If it is wedged, or that
// halt fails, the destructor waits no longer and frees nothing: it leaks its pages and the
// leases, never calling their release. So
// - what the leases came from must stay alive for the rest of the program (static storage):
//   a buffer pool destroyed with one still out panics, rather than reuse the memory. The
//   same goes for an object that lends the driver its own members, as
//   usb::cdc::ecm_device and usb::hid::keyboard do;
// - init() of a new driver on the controller finds it running, clears Run/Stop and refuses
//   with `halt_timeout` until it has halted; then it resets the controller and works.
//
// Memory. Everything the controller sees comes from the page allocator `A` and is mapped
// with the domain's map_static; none of it is in the driver object. The controller says how
// much: init() takes the event ring, the command ring, the input context and the DCBAA (two
// pages), and what the controller asks for as scratchpads (its pages, and two for their
// list). A device takes one run when its first transfer to address 0 comes: its context,
// rings for six endpoints and the driver's record of it; more endpoints take a page for each
// four. The run goes back when the controller has completed the device's Disable Slot, or has
// halted, never before. There is no limit but the controller's slots and the 127 USB
// addresses. A page refused, or one the controller cannot reach (above 4 GiB without AC64),
// is `no_memory` from init() and `no_buffer_space` for that transfer; nothing taken for it
// stays taken, other devices go on, and a later attempt may succeed.
//
// Interrupts: interrupter 0 with one event ring segment. The platform delivers the
// controller's MSI-X, MSI or INTx (a composition binds it; hal/xhci never names a
// platform); it only wakes the core, poll() does the work and acknowledges IMAN.IP and
// USBSTS.EINT. Without an interrupt, polling poll() alone works (the event ring is read
// either way).
//
// Bounded waits: each of init's register waits (CNR, HCRST, HCH) at most `reset_limit`
// by the clock given to init (and `wait_polls` reads, for a clock that does not move);
// the legacy-support handoff `reset_limit`; the halt at shutdown or after a fatal error
// `halt_limit`.
//
// Hardware assumptions (recorded per CLAUDE.md): the DMA domain is coherent (rings and
// contexts are shared without cache maintenance: a non-coherent domain does not
// compile); the CPU is little-endian (TRBs and contexts are written in place).
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): a TRB's other words before the cycle bit
// that hands it over, and the ring and contexts before a doorbell or Run/Stop, after a
// dma_wmb; an event's cycle bit before its other words after a dma_rmb, and the events
// read before ERDP returns their slots, and an IN buffer read before it is queued again,
// after another dma_rmb.
//
// The member functions' bodies are in detail/xhci_impl.hpp (bring-up, rings, slots,
// commands and TDs) and detail/xhci_events.hpp (the event ring, what each event changes,
// and the teardown), included at the end.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/error.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/controller.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/xhci/spec.hpp>

namespace vtr::xhci {

static_assert(std::endian::native == std::endian::little, "TRBs and contexts are little-endian");

inline constexpr unsigned ring_trbs = 64;    // per transfer ring, the last a link TRB
inline constexpr unsigned command_trbs = 32; // the command ring, the last a link TRB
inline constexpr unsigned event_trbs = 256;  // the one event ring segment (4 KiB)
inline constexpr std::uint32_t page_bytes = 4096;
// The largest transfer: 16 TRBs of 64 KiB (17 when the buffer does not start on a line).
inline constexpr std::uint32_t max_transfer = 16 * max_trb_bytes;
inline constexpr time::duration command_limit = time::seconds(5);
inline constexpr time::duration reset_limit = time::seconds(1);
inline constexpr time::duration halt_limit = time::milliseconds(100); // HCH within 16 ms
// How often a controller that did not halt is looked at again.
inline constexpr time::duration wedged_recheck = time::milliseconds(1);
// An endpoint that Stop Endpoint does not stop: how often it is sent again, and how long
// after the first failure the controller is halted instead.
inline constexpr time::duration stop_recheck = time::milliseconds(1);
inline constexpr time::duration stop_limit = time::milliseconds(100);
inline constexpr std::uint32_t wait_polls = 10'000'000;
inline constexpr std::uint16_t interrupt_moderation = 160; // 40 us (250 ns units)

enum class init_error : std::uint8_t {
  no_device,     // the capability registers are not an xHCI controller's, or place a
                 // register set outside the bus's window
  unsupported,   // no 4 KiB page size
  reset_timeout, // CNR or HCRST never cleared
  halt_timeout,  // the controller did not halt (before the reset; or this driver is
                 // wedged: try again later) or start
  no_memory,     // no pages for the rings, contexts and scratchpads, the domain could not
                 // map them, or it maps them above 4 GiB for a controller without AC64
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::no_device:
    return "no USB controller of this kind is at this address, or it is switched off";
  case init_error::unsupported:
    return "the USB controller cannot work with memory in pages of 4096 bytes";
  case init_error::reset_timeout:
    return "the USB controller does not come out of its reset";
  case init_error::halt_timeout:
    return "the USB controller does not stop, or does not start: try again later";
  case init_error::no_memory:
    return "there is too little memory for the USB controller, or none that it can reach";
  }
  return "unknown error";
}

struct host_stats {
  std::uint64_t transfers = 0, tds = 0, commands = 0;
  std::uint64_t short_packets = 0, stalls = 0, babble = 0, transaction_errors = 0, other_errors = 0;
  std::uint64_t cancels = 0;          // Stop Endpoint for a cancellation
  std::uint64_t set_aside = 0;        // TDs stopped for a request that resets their toggle
  std::uint64_t stop_retries = 0;     // Stop Endpoint answered as if the endpoint may yet run
  std::uint64_t stop_timeouts = 0;    // ... until stop_limit: the controller was halted
  std::uint64_t resets = 0;           // Reset Endpoint after a halt
  std::uint64_t dequeues = 0;         // Set TR Dequeue Pointer
  std::uint64_t reconfigurations = 0; // endpoints dropped and added (stale, or changed)
  std::uint64_t stale_marks = 0;      // endpoints whose toggle the device reset
  std::uint64_t evaluations = 0;      // Evaluate Context (EP0's packet size)
  std::uint64_t hub_updates = 0;      // slots marked hubs
  std::uint64_t slots_enabled = 0, slots_disabled = 0;
  std::uint64_t command_failures = 0;   // a completion code other than success
  std::uint64_t recovery_fallbacks = 0; // a recovery command failed: endpoint left stale
  std::uint64_t stray_events = 0;       // naming no running TD or outstanding command
  std::uint64_t unknown_events = 0;     // of a type this driver does not use
  std::uint64_t event_ring_full = 0;
  std::uint64_t port_changes = 0, port_losses = 0; // slots doomed by a loss
  std::uint64_t no_slot = 0; // a device refused: the controller's slots in use, or no pages
  std::uint64_t no_ring = 0; // an endpoint refused: no page for its ring
  std::uint64_t dma_map_failures = 0;
  std::uint64_t no_route = 0; // a hub deeper than the route string's five tiers
  std::uint64_t command_timeouts = 0, host_errors = 0, halt_timeouts = 0;
  std::uint64_t handoff_timeouts = 0; // the firmware kept the controller past reset_limit
};

// What host::init calls between, when its caller has nothing to do there.
struct nothing {
  void operator()() const noexcept {}
};

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A = alloc::pages>
class host;

// One root port of a host as a usb::root_hub and usb::host_controller, for code written
// against a controller with one port (usb::reset_root_port, cdc::root_path, hub_path).
template <class H>
class port_view {
public:
  static constexpr bool translates_transactions = H::translates_transactions;
  port_view(H& h, unsigned port) noexcept : h_(&h), n_(port) {}
  usb::port_status port() noexcept { return h_->port(n_); }
  void set_port_reset(bool on) noexcept { h_->set_port_reset(n_, on); }
  void submit(usb::transfer& t) noexcept { h_->submit(t); }
  bool poll() noexcept { return h_->poll(); }
  [[nodiscard]] unsigned number() const noexcept { return n_; }
  [[nodiscard]] H& controller() noexcept { return *h_; }

private:
  H* h_;
  unsigned n_;
};

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
class host {
  static_assert(Dma::coherent, "rings and contexts need a coherent DMA domain");

public:
  // Full- and low-speed devices behind hubs go through the hubs' TTs (the slot context
  // names them): usb::hub_device enumerates them (vtr/usb/hub.hpp).
  static constexpr bool translates_transactions = true;

  // `pages`: where the controller's memory comes from (see Memory above).
  explicit host(A pages = A{}) noexcept : pages_(pages) {}
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  // shutdown(); a controller that did not halt keeps every page, lease and mapping it has
  // (see Quarantine above).
  ~host();

  // Takes the controller from firmware (legacy support), halts and resets it, and brings
  // it up: slots enabled, DCBAA, scratchpads, command ring, interrupter 0 with its event
  // ring, interrupts on, running, ports powered. `bus`: its registers (BAR 0), of which
  // `bus_bytes` are the controller's (the BAR's size, or the device tree's): the register
  // sets' offsets come from the controller, and nothing past `bus_bytes` is accessed;
  // `clock`: for the bounded waits and the command limit. `was_reset()` is called once the
  // controller has been reset, before it is given memory: a caller that had ended its DMA (see
  // dma_ended) lets it go on there, and not before, when it might still use what it had.
  template <class WasReset = nothing>
  std::expected<void, init_error> init(B bus, std::uint64_t bus_bytes, Dma& dma,
                                       time::clock_ref clock, WasReset was_reset = {}) noexcept;

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  // The controller did not halt when it was told to and may still write to memory: see
  // Quarantine above.
  [[nodiscard]] bool wedged() const noexcept { return wedged_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] unsigned ports() const noexcept { return ports_; }
  // Devices at once: the controller's slots, at most the 127 USB addresses.
  [[nodiscard]] unsigned slots_enabled_limit() const noexcept { return slots_en_; }
  [[nodiscard]] unsigned scratchpads() const noexcept { return scratchpads_; }
  [[nodiscard]] unsigned context_bytes() const noexcept { return stride_; }
  // The USB major revision of root port `n` (2 or 3; 0 if no protocol capability names it).
  [[nodiscard]] unsigned port_major(unsigned n) const noexcept {
    return n >= 1 && n <= ports_ ? port_info_[n - 1].major : 0;
  }
  // Whether the device that was enumerated at `address` is still there. A USB 3 port that got
  // another device meanwhile looks as before; this does not.
  [[nodiscard]] bool has(std::uint8_t address) const noexcept {
    return address < addr_.size() && addr_[address] != 0;
  }
  // The controller slot of USB address `a` (0: none), for diagnostics and tests.
  [[nodiscard]] std::uint8_t slot_of(std::uint8_t a) const noexcept {
    return a < addr_.size() && addr_[a] != 0 ? slots_[addr_[a] - 1]->id : 0;
  }
  // Transfers on rings or waiting for their endpoint.
  [[nodiscard]] unsigned running() const noexcept;
  // The interrupt is pending (IMAN.IP): what a level-triggered line follows.
  [[nodiscard]] bool interrupt_pending() noexcept {
    return ready_ && (rd(rt_ + rt::interrupter + rt::iman) & bits::iman_ip) != 0;
  }

  // --- root ports (1 to ports()) -------------------------------------------------------------
  usb::port_status port(unsigned n) noexcept;
  // A reset starts with `on` (PR; on a USB 3 port a hot reset); the controller ends it
  // itself (PRC), so `off` does nothing. Every slot below the port is doomed, and the next
  // device at address 0 is the one on this port: one on another port that took no address is
  // doomed as well, and its port, if a USB 2 one, disabled until it is reset again.
  void set_port_reset(unsigned n, bool on) noexcept;
  port_view<host> root_port(unsigned n) noexcept { return {*this, n}; }

  // --- host_controller -------------------------------------------------------------------------
  void submit(usb::transfer& t) noexcept {
    ++stats_.transfers;
    q_.submit(t);
  }

  bool poll() noexcept;
  // When poll() has something to do that no interrupt announces: a command's limit, a Stop
  // Endpoint to send again, or the next look at a wedged controller; instant::max() for none.
  [[nodiscard]] time::instant next_due() noexcept {
    if (wedged_)
      return clock_.now() + wedged_recheck;
    return cmd_.active ? std::min(stop_due_, cmd_.issued + command_limit) : stop_due_;
  }

  // Halts the controller (at most halt_limit), fails every transfer with closed, and gives
  // back the pages; a controller that does not halt leaves the driver wedged().
  // init() brings it up again.
  void shutdown() noexcept;

  // The caller has ended the controller's DMA by other means, as a PCI function's can be: a
  // wedged() driver gives back what it kept, and is wedged no more.
  void dma_ended() noexcept {
    if (wedged_)
      end_quarantine();
  }

private:
  // --- state ---------------------------------------------------------------------------------
  struct path {
    std::uint8_t root_port = 0;
    std::uint32_t route = 0;
    std::uint8_t tier = 0;   // hubs between the root port and the device
    std::int8_t parent = -1; // the hub's slot record, -1 on a root port
    std::uint8_t parent_port = 0;
    std::uint8_t tt_slot = 0, tt_port = 0; // the high-speed hub whose TT serves it
  };
  struct attach {
    bool valid = false;
    path where{};
  };
  using ring = trb[ring_trbs]; // a transfer ring, the last TRB a link
  // Memory taken from the allocator and mapped; `start` null for none.
  struct run {
    std::byte* start = nullptr;
    std::uint64_t at = 0; // its bus address
  };
  // An endpoint of a device.
  struct endpoint {
    usb::transfer* current = nullptr; // the transfer that has it, null when none does
    trb* ring = nullptr;              // its transfer ring, null when it has none
    std::uint64_t ring_bus = 0;       // the ring's bus address
    std::uint8_t ring_number = 0;     // the ring's bit in the slot's `rings_free`
    bool configured = false, stale = false;
    std::uint8_t type = 0;
    std::uint16_t mps = 0;
    std::uint8_t interval = 0;
    std::uint16_t enq = 0;
    bool cycle = true;
    // The transfer on it.
    bool queued = false, done = false, mapped = false, in = false;
    bool need_stop = false, need_reset = false, reset_tsp = false, need_dequeue = false;
    bool need_hub = false, need_deconfigure = false, need_address = false;
    bool short_seen = false, cmd_busy = false;
    // Its Stop Endpoint failed though it may yet run: since `stop_since`, and until
    // `stop_due_` it is not sent again (`stop_waits`). Only with need_stop.
    bool stop_again = false, stop_waits = false;
    std::uint32_t stop_since = 0; // low half of the clock's microseconds
    // The stop is for a request on EP0 that resets the device's toggle: the transfer goes
    // back on the ring after the request. Only with need_stop; a cancellation wins.
    bool set_aside = false;
    std::uint16_t td_first = 0, td_count = 0;
    std::uint32_t moved = 0; // bytes, as far as an event has said
    io::result<std::size_t> result{std::size_t{0}};
    intrusive_list<usb::transfer> waiting; // for the endpoint, behind `current`
    // While wedged_, the lease of the transfer that was on the ring: the controller may
    // still use it. Empty otherwise.
    vtr::lease kept;
    machine::dma_direction kept_dir = machine::dma_direction::to_device;
  };
  enum class slot_state : std::uint8_t { wanted, enabling, enabled, default_, addressed };
  struct config_map {
    std::uint8_t value = 0;               // bConfigurationValue, 0: none
    std::array<std::uint8_t, 32> iface{}; // by DCI: the interface, 0xff none
  };
  // The controller's part of a device's memory, first in its run and mapped.
  static constexpr unsigned first_rings = 6, page_rings = page_bytes / sizeof(ring);
  struct alignas(page_bytes) device_memory {
    std::byte context[2048]; // the device context, of 32- or 64-byte entries
    ring rings[first_rings];
  };
  static_assert(sizeof(device_memory) == 2 * page_bytes);
  struct ring_page {
    ring* rings = nullptr;
    std::uint64_t at = 0; // its bus address
  };
  // A device: the driver's record, behind its device_memory in the same run (the mapping
  // ends before it). Alive from the first transfer to address 0 until its Disable Slot has
  // completed or the controller has halted.
  struct slot {
    device_memory* memory = nullptr;
    std::uint64_t at = 0;                               // `memory`'s bus address
    std::uint64_t rings_free = (1u << first_rings) - 1; // rings it holds and no endpoint uses
    std::array<ring_page, (31 - first_rings + page_rings - 1) / page_rings> more{};
    std::int8_t index = 0; // in slots_
    slot_state st = slot_state::wanted;
    std::uint8_t id = 0; // the controller's slot ID
    path where{};
    usb::speed speed = usb::speed::full;
    std::uint32_t psiv = 1;
    std::uint8_t address = 0;
    std::uint16_t ep0_mps = 0;
    bool doomed = false, disabling = false;
    bool hub = false, mtt = false;
    std::uint8_t hub_ports = 0, ttt = 0;
    std::uint8_t dev_class = 0, dev_protocol = 0;
    io::error doom_error = io::error::not_connected;
    std::uint32_t active = 0; // DCIs with a transfer
    std::array<endpoint, 32> ep{};
    std::array<config_map, 2> maps{};
    std::uint8_t next_map = 0;
    const config_map* config = nullptr; // the configuration in use, if its map is known
  };
  struct command {
    bool active = false;
    std::uint8_t kind = 0;
    std::int8_t slot = -1;
    std::uint8_t dci = 0;
    std::uint8_t variant = 0; // Address Device: BSR; Configure Endpoint: what for
    // cfg_drop: the DCIs it drops. Not configured() while it is out, their rings kept: the
    // controller may use them until it completes, and after it when it fails.
    std::uint32_t dropped = 0;
    std::uint64_t at = 0; // the TRB's bus address
    time::instant issued{};
  };
  enum : std::uint8_t { cfg_endpoint = 0, cfg_hub = 1, cfg_drop = 2 };
  struct port_protocol {
    std::uint8_t major = 0;
    std::uint8_t slot_type = 0;
    std::uint8_t psi_first = 0, psi_count = 0; // into psi_
  };

  // The controller's memory that is no device's: every structure aligned past what the
  // specification asks and placed so none crosses a 4 KiB page (or a 64 KiB line). The list
  // of the scratchpads' bus addresses follows it when there are any (one of more than 512
  // crosses a page, and is contiguous there).
  struct alignas(page_bytes) memory {
    trb events[event_trbs];
    alignas(64) std::byte input[33 * 64]; // the control context and 32 of a device's
    alignas(64) std::uint64_t dcbaa[usb::max_address + 1];
    alignas(64) struct {
      std::uint64_t base;
      std::uint32_t size, reserved;
    } erst[1];
    alignas(64) trb commands[command_trbs];
  };
  static_assert(sizeof(memory) == 2 * page_bytes);
  static constexpr std::size_t scratchpad_list_bytes = 2 * page_bytes; // 1023 at most
  [[nodiscard]] std::size_t memory_bytes() const noexcept {
    return sizeof(memory) + (scratchpads_ == 0 ? 0 : scratchpad_list_bytes);
  }
  [[nodiscard]] std::size_t scratchpad_bytes() const noexcept {
    return std::size_t{scratchpads_} * page_bytes;
  }

  // `bytes` of zeroed pages, the first `shared` of them mapped where the controller can
  // reach; a null run, with nothing taken, when either cannot be had.
  run take_run(std::size_t bytes, std::size_t shared) noexcept;
  void give_run(void* start, std::size_t bytes, std::size_t shared) noexcept;
  // The memory and record of a new device as slots_[index], or null.
  slot* take_slot(unsigned index) noexcept;
  void give_slot(slot& s) noexcept;

  // --- registers -------------------------------------------------------------------------------
  std::uint32_t rd(std::uint32_t off) noexcept {
    return r_.bus().template read<std::uint32_t>(off);
  }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    r_.bus().template write<std::uint32_t>(off, v);
  }
  // 64-bit registers as two dword writes, low first (the controller acts on the high one).
  void wr64(std::uint32_t off, std::uint64_t v) noexcept {
    wr(off, static_cast<std::uint32_t>(v));
    wr(off + 4, static_cast<std::uint32_t>(v >> 32));
  }
  std::uint32_t portsc(unsigned n) const noexcept {
    return op_ + op::ports + op::port_stride * (n - 1) + op::portsc;
  }
  template <class F>
  bool wait(F done, time::duration limit) noexcept;

  // The bus address of a place in *mem_ or the scratchpad list behind it.
  std::uint64_t bus_of(const void* p) const noexcept {
    return base_ + static_cast<std::uint64_t>(static_cast<const std::byte*>(p) -
                                              reinterpret_cast<const std::byte*>(mem_));
  }

  // The legacy support handoff (7.1.1) and the supported protocols (7.2).
  void read_extended_capabilities(std::uint64_t bus_bytes) noexcept;
  void take_ownership(std::uint32_t at) noexcept;
  void read_protocol(std::uint32_t at, std::uint32_t head, std::uint64_t bus_bytes) noexcept;
  usb::speed speed_of(unsigned n, unsigned psiv) const noexcept;

  // --- contexts --------------------------------------------------------------------------------
  std::uint32_t* ctx(std::byte* base, unsigned index) noexcept {
    return reinterpret_cast<std::uint32_t*>(base + std::size_t{index} * stride_);
  }
  unsigned ep_state(slot& s, unsigned dci) noexcept {
    return ep_ctx::state(ctx(s.memory->context, dci)[0]);
  }
  // The input context with the slot context of `s` (route, speed, port, TT, hub fields).
  void begin_input(slot& s, std::uint32_t drop, std::uint32_t add) noexcept;
  void input_endpoint(unsigned dci, const endpoint& e, std::uint64_t dequeue) noexcept;

  // --- rings -----------------------------------------------------------------------------------
  // Gives `e`, an endpoint of `s`, a ring: one the slot holds, else one of a new page.
  bool take_ring(slot& s, endpoint& e) noexcept;
  void reset_ring(endpoint& e) noexcept;
  void free_ring(slot& s, endpoint& e) noexcept;
  std::uint64_t ring_at(const endpoint& e, unsigned i) const noexcept {
    return e.ring_bus + i * sizeof(trb);
  }
  std::uint64_t dequeue_of(const endpoint& e) const noexcept {
    return ring_at(e, e.enq) | (e.cycle ? 1u : 0u);
  }
  // Writes `t` at the enqueue point (its cycle bit: the producer's, or the opposite for the
  // TD's first TRB, flipped last), passing the link TRB, which carries the chain bit when
  // it falls inside a chained run of TRBs (4.11.5.1). Returns the TRB's index.
  unsigned push(endpoint& e, trb t, bool first) noexcept;

  void issue(trb t, std::uint8_t kind, int slot_index, unsigned dci, std::uint8_t variant) noexcept;

  // --- binding a transfer to a slot and endpoint ------------------------------------------------
  static bool is_set_address(const usb::transfer& t) noexcept {
    return t.p->type == usb::transfer_type::control && t.setup.request_type == 0 &&
           t.setup.request == usb::request::set_address;
  }
  void fail(usb::transfer& t, io::error e) noexcept { q_.finish(t, std::unexpected(e)); }

  void bind(usb::transfer& t) noexcept;
  void activate(slot& s, unsigned dci, usb::transfer& t) noexcept;
  // The slot of the device at address 0: one enabled for the last reset and not addressed.
  int default_slot() noexcept;
  int new_slot(const path& where, usb::speed spd) noexcept;
  // A port is about to be reset, whose device answers at address 0 next: root port `next`, or
  // a hub's (0). The device that was there and took no address loses its slot and, on a USB 2
  // root port, the port (a USB 3 one is on a link of its own, and stays).
  void free_address_zero(std::uint8_t next) noexcept;
  // Writes PED (RW1C) to an enabled USB 2 port. (One in reset is not enabled: on_port() does it
  // when the reset has ended.)
  void disable_port(unsigned n) noexcept;

  // --- dooming and releasing slots -------------------------------------------------------------
  template <class F>
  void doom(F which, io::error why = io::error::not_connected) noexcept;
  // Every transfer of slot `s` completed with its doom error, and its memory given back,
  // the record with it (its controller slot is disabled already or never was enabled, or
  // the controller has halted); while wedged_ the memory stays.
  void release(slot& s) noexcept;

  // The transfer on endpoint `dci` of `s` completes with its result; the next waiting one
  // takes the endpoint (`next`).
  void complete(slot& s, unsigned dci, bool next = true) noexcept;

  // --- the work of a poll ----------------------------------------------------------------------
  bool service() noexcept;

  // Whether the endpoint can take a TD now (no command needed first, and no request on EP0
  // that resets its toggle).
  bool ready_to_queue(slot& s, unsigned dci) noexcept;
  // The endpoints, by DCI, whose data toggles the device resets when `r` succeeds.
  static std::uint32_t resets_toggles(const slot& s, const usb::setup_packet& r) noexcept;
  // Stops the TDs of those endpoints, to be queued again later; true once none runs.
  bool set_aside(slot& s, std::uint32_t endpoints) noexcept;
  bool matches(const slot& s, const endpoint& e, const usb::pipe& p) const noexcept {
    return e.type == ep_ctx::type_of(p.type, p.dir) && e.mps == p.max_packet &&
           e.interval == ep_ctx::interval(p.type, s.speed, p.interval);
  }

  // Picks the next command: Disable Slot for doomed slots first, then each endpoint's
  // recovery, then what a waiting transfer needs. True if one was issued.
  bool next_command() noexcept;

  bool command_for(unsigned i, slot& s, unsigned d) noexcept;
  void finish_now(slot& s, unsigned d, io::error why) noexcept;

  // --- TDs -------------------------------------------------------------------------------------
  void queue_td(slot& s, unsigned d) noexcept;
  static unsigned chunk_count(std::uint64_t addr, std::uint32_t length) noexcept;
  // The position of ring index `i` in the endpoint's TD (counting link TRBs), or -1.
  int td_position(const endpoint& e, unsigned i) const noexcept;
  // The data bytes of the TD's TRBs before position `pos`.
  std::uint32_t bytes_before(const endpoint& e, int pos) const noexcept;

  // --- events ----------------------------------------------------------------------------------
  bool read_events() noexcept;

  void on_event(const event& ev) noexcept;

  slot* by_id(std::uint8_t id) noexcept;

  void on_transfer(const event& ev) noexcept;
  void halted(endpoint& e, io::error why, bool keep_toggle) noexcept;

  // A TD that ended well: the lease committed and handed back after what the request
  // means for the controller's view of the device.
  void td_done(slot& s, unsigned d, std::size_t moved) noexcept;

  // What a completed control request changes in the controller's view (header).
  void snoop(slot& s, endpoint& e, const usb::transfer& t, std::size_t moved) noexcept;
  // Whether request `r` to `s` is about a port, `s` being a hub; and is the port's reset.
  static bool to_hub_port(const slot& s, const usb::setup_packet& r) noexcept {
    return r.request_type == (usb::request_type::class_ | usb::request_type::to_other) &&
           s.dev_class == usb::class_hub && r.index >= 1 && r.index <= usb::hub_max_ports;
  }
  static bool resets_hub_port(const slot& s, const usb::setup_packet& r) noexcept {
    return to_hub_port(s, r) && r.request == usb::request::set_feature &&
           r.value == usb::hub_feature::port_reset;
  }
  // The next device at address 0 is behind port `port` of hub `s`.
  void expect_behind(const slot& s, int me, std::uint8_t port) noexcept;
  void mark_stale(slot& s, std::uint32_t endpoints) noexcept;
  // The endpoints of a configuration descriptor, by DCI, with their interface (kept for
  // the last two configurations read, matched by value at SET_CONFIGURATION).
  void read_config_map(slot& s, std::span<const std::byte> data) noexcept;

  void on_command(const event& ev) noexcept;
  void on_configured(slot& s, endpoint& e, const command& c, bool ok, std::uint8_t code) noexcept;
  void on_stopped(endpoint& e, std::uint8_t code, unsigned state) noexcept;
  void stop_later(endpoint& e) noexcept;
  // The endpoints whose Stop Endpoint waited may send it again, once `stop_due_` is past.
  void release_stops() noexcept;
  // A recovery command failed: the endpoint is dropped and added before its next use.
  void fallback(endpoint& e) noexcept;

  void on_port(unsigned n) noexcept;

  // --- the end ---------------------------------------------------------------------------------
  void fail_controller() noexcept { halt_and_release(); }
  void halt_and_release() noexcept;
  // USBSTS.HCHalted reads 1. All ones is no answer: a function that left the bus.
  bool at_halt() noexcept {
    const std::uint32_t status = rd(op_ + op::usbsts);
    return status != 0xffffffffu && (status & bits::sts_hch) != 0;
  }
  // Run/Stop is clear: waits for the halt, or marks the driver wedged.
  void await_halt() noexcept;
  // Wedged: once the controller has halted, gives the quarantined leases and the pages
  // back. False: it has not.
  bool leave_quarantine() noexcept;
  void end_quarantine() noexcept;
  // Every page back, unless wedged_.
  void give_memory() noexcept;

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  time::clock_ref clock_{null_clock_};
  std::uint32_t op_ = 0, rt_ = 0, db_ = 0, hcc_ = 0;
  unsigned slots_en_ = 0, ports_ = 0, scratchpads_ = 0, stride_ = 32;
  std::uint64_t base_ = 0; // *mem_'s bus address
  bool ready_ = false;
  bool wedged_ = false;                        // the controller did not halt; never with ready_
  std::array<port_protocol, 255> port_info_{}; // as many as HCSPARAMS1 can count
  std::array<psi, 32> psi_{};
  unsigned psi_used_ = 0;
  unsigned cmd_enq_ = 0, ev_deq_ = 0, first_at_ = 0;
  bool cmd_cycle_ = true, ev_cycle_ = true;
  command cmd_{};
  // When every endpoint that waits to send Stop Endpoint again may: max() while none does.
  time::instant stop_due_ = time::instant::max();
  // Where the device is that answers at address 0 next: set by a port's reset, taken by the
  // slot that the first transfer to address 0 makes. While it is valid, no slot is unaddressed.
  attach pending_{};
  std::uint8_t zero_port_ = 0; // the root port reset last, until its device has an address; or 0
  // The first slots_en_ in use; null: none. Who holds an index of it, and what ends that:
  // addr_ and pending_.where.parent, when the device is doomed; another record's
  // where.parent, when it is released (that record is doomed with it); cmd_.slot, when the
  // command completes, before which the record is not released. So a new device that takes
  // the index is not taken for the old one.
  std::array<slot*, usb::max_address> slots_{};
  std::array<std::uint8_t, usb::max_address + 1> addr_{}; // slots_ index + 1, by USB address
  usb::transfer_queue q_;
  host_stats stats_{};
  // Held from init() until the controller has halted; `pads_` null when it asks for none.
  memory* mem_ = nullptr;
  std::byte* pads_ = nullptr;
  [[no_unique_address]] A pages_;

  struct null_clock {
    time::instant now() noexcept { return {}; }
  };
  static inline null_clock null_clock_{};
};

} // namespace vtr::xhci

#include <vtr/xhci/detail/xhci_events.hpp> // IWYU pragma: export
#include <vtr/xhci/detail/xhci_impl.hpp>   // IWYU pragma: export
