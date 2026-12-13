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
//    slot for it (Enable Slot, Address Device with BSR=1: the Default state);
//  - SET_ADDRESS(a) to address 0 is not sent: it becomes Address Device with BSR=0 (the
//    controller sends its own SET_ADDRESS), and USB address a then names that slot;
//  - a pipe's endpoint is configured (Configure Endpoint) the first time it is used, and
//    again when its type, packet size or interval changed, or the device reset the
//    endpoint's data toggle: a successful SET_CONFIGURATION, SET_INTERFACE (the endpoints
//    of that interface, from the configuration descriptors the device returned) or
//    CLEAR_FEATURE(ENDPOINT_HALT) marks the endpoints it reset stale, and a stale one is
//    dropped and added (the controller's sequence state back to DATA0) before its next use;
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
// Cancellation is Stop Endpoint, then Set TR Dequeue Pointer past the TD; the transfer
// completes with canceled only after the stop, when the controller no longer touches its
// buffer (one that completed first delivers its data). A transfer not yet on a ring
// completes at once. Port loss (a root port that disconnects or is disabled, a hub port
// reset or disabled, a root port reset) dooms the slots below it: Disable Slot, after
// which their transfers complete with not_connected. A command that does not complete
// within `command_limit` (5 s), or a host system or controller error, halts the
// controller (it does no DMA once halted) and fails every transfer with closed.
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
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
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

// What a composition sizes: device slots (and device contexts), transfer rings (one per
// endpoint in use, the control endpoints included) and scratchpad pages (what the
// controller asks for in HCSPARAMS2 must fit, or init fails with no_memory).
template <unsigned Slots = 8, unsigned Rings = 24, unsigned Scratchpads = 8>
struct limits {
  static_assert(Slots >= 1 && Slots <= 32, "1 to 32 device slots");
  static_assert(Rings >= 1 && Rings <= 32, "1 to 32 transfer rings");
  static_assert(Scratchpads <= 1023, "HCSPARAMS2 counts at most 1023 scratchpads");
  static constexpr unsigned slots = Slots, rings = Rings, scratchpads = Scratchpads;
};

inline constexpr unsigned ring_trbs = 64;    // per transfer ring, the last a link TRB
inline constexpr unsigned command_trbs = 32; // the command ring, the last a link TRB
inline constexpr unsigned event_trbs = 256;  // the one event ring segment (4 KiB)
inline constexpr unsigned max_ports = 32;    // root ports this driver keeps state for
inline constexpr std::uint32_t page_bytes = 4096;
// The largest transfer: 16 TRBs of 64 KiB (17 when the buffer does not start on a line).
inline constexpr std::uint32_t max_transfer = 16 * max_trb_bytes;
inline constexpr time::duration command_limit = time::seconds(5);
inline constexpr time::duration reset_limit = time::seconds(1);
inline constexpr time::duration halt_limit = time::milliseconds(100); // HCH within 16 ms
inline constexpr std::uint32_t wait_polls = 10'000'000;
inline constexpr std::uint16_t interrupt_moderation = 160; // 40 us (250 ns units)

enum class init_error : std::uint8_t {
  no_device,     // the capability registers are not an xHCI controller's
  unsupported,   // no 4 KiB page size
  reset_timeout, // CNR or HCRST never cleared
  halt_timeout,  // the controller did not halt (before the reset) or start
  no_memory,     // the domain could not map the rings and contexts (or above 4 GiB
                 // without AC64), or the controller wants more scratchpads than `limits`
};

struct host_stats {
  std::uint64_t transfers = 0, tds = 0, commands = 0;
  std::uint64_t short_packets = 0, stalls = 0, babble = 0, transaction_errors = 0, other_errors = 0;
  std::uint64_t cancels = 0;          // Stop Endpoint for a cancellation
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
  std::uint64_t no_slot = 0;                       // no slot record or controller slot free
  std::uint64_t no_ring = 0;                       // no transfer ring free
  std::uint64_t dma_map_failures = 0;
  std::uint64_t no_route = 0; // a hub deeper than the route string's five tiers
  std::uint64_t command_timeouts = 0, host_errors = 0, halt_timeouts = 0;
  std::uint64_t handoff_timeouts = 0; // the firmware kept the controller past reset_limit
};

template <regs::bus B, machine::dma_domain Dma, class L = limits<>>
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

template <regs::bus B, machine::dma_domain Dma, class L>
class host {
  static_assert(Dma::coherent, "rings and contexts need a coherent DMA domain");

public:
  // Full- and low-speed devices behind hubs go through the hubs' TTs (the slot context
  // names them): usb::hub_device enumerates them (vtr/usb/hub.hpp).
  static constexpr bool translates_transactions = true;

  host() noexcept = default;
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  ~host() { shutdown(); }

  // Takes the controller from firmware (legacy support), halts and resets it, and brings
  // it up: slots enabled, DCBAA, scratchpads, command ring, interrupter 0 with its event
  // ring, interrupts on, running, ports powered. `bus`: its registers (BAR 0); `clock`:
  // for the bounded waits and the command limit.
  std::expected<void, init_error> init(B bus, Dma& dma, time::clock_ref clock) noexcept {
    shutdown();
    r_ = regs::block<B>(bus);
    dma_ = &dma;
    clock_ = clock;
    const std::uint32_t c0 = rd(cap::caplength);
    op_ = c0 & 0xff;
    const std::uint32_t version = c0 >> 16;
    const std::uint32_t hcs1 = rd(cap::hcsparams1), hcs2 = rd(cap::hcsparams2);
    hcc_ = rd(cap::hccparams1);
    db_ = rd(cap::dboff) & ~3u;
    rt_ = rd(cap::rtsoff) & ~31u;
    if (c0 == 0xffffffffu || op_ < 0x20 || version < 0x0090 || version > 0x01ff ||
        bits::max_slots(hcs1) == 0 || bits::max_intrs(hcs1) == 0 || db_ < op_ || rt_ < op_)
      return std::unexpected(init_error::no_device);
    slots_en_ = std::min<unsigned>(bits::max_slots(hcs1), L::slots);
    ports_ = std::min<unsigned>(bits::max_ports(hcs1), max_ports);
    scratchpads_ = bits::scratchpads(hcs2);
    if (scratchpads_ > L::scratchpads)
      return std::unexpected(init_error::no_memory);
    stride_ = (hcc_ & bits::hcc_csz) ? 64 : 32;
    read_extended_capabilities();

    if (!wait([&] { return !(rd(op_ + op::usbsts) & bits::sts_cnr); }, reset_limit))
      return std::unexpected(init_error::reset_timeout);
    if (!(rd(op_ + op::usbsts) & bits::sts_hch)) {
      wr(op_ + op::usbcmd, rd(op_ + op::usbcmd) & ~bits::cmd_run);
      if (!wait([&] { return (rd(op_ + op::usbsts) & bits::sts_hch) != 0; }, reset_limit))
        return std::unexpected(init_error::halt_timeout);
    }
    wr(op_ + op::usbcmd, bits::cmd_hcrst);
    if (!wait(
            [&] {
              return !(rd(op_ + op::usbcmd) & bits::cmd_hcrst) &&
                     !(rd(op_ + op::usbsts) & bits::sts_cnr);
            },
            reset_limit))
      return std::unexpected(init_error::reset_timeout);
    if (!(rd(op_ + op::pagesize) & 1))
      return std::unexpected(init_error::unsupported);

    std::memset(static_cast<void*>(&mem_), 0, sizeof(mem_));
    const auto span =
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(&mem_), sizeof(mem_));
    const auto base = dma.map_static(span);
    if (!base)
      return std::unexpected(init_error::no_memory);
    if (!(hcc_ & bits::hcc_ac64) && base->value + sizeof(mem_) > 0x1'0000'0000ull) {
      dma.unmap_static(span);
      return std::unexpected(init_error::no_memory);
    }
    base_ = base->value;
    mapped_ = true;

    wr(op_ + op::config, slots_en_);
    for (unsigned i = 0; i < scratchpads_; ++i)
      mem_.scratch_array[i] = bus_of(mem_.scratch[i]);
    if (scratchpads_ > 0)
      mem_.dcbaa[0] = bus_of(mem_.scratch_array);
    wr64(op_ + op::dcbaap, bus_of(mem_.dcbaa));
    trb& link = mem_.commands[command_trbs - 1];
    link.parameter = bus_of(mem_.commands);
    link.control = ctl::type(trb_type::link) | ctl::toggle_cycle;
    cmd_enq_ = 0;
    cmd_cycle_ = true;
    wr64(op_ + op::crcr, bus_of(mem_.commands) | bits::crcr_rcs);
    mem_.erst[0] = {bus_of(mem_.events), event_trbs, 0};
    ev_deq_ = 0;
    ev_cycle_ = true;
    const std::uint32_t ir = rt_ + rt::interrupter;
    wr(ir + rt::erstsz, 1);
    wr64(ir + rt::erdp, bus_of(mem_.events));
    wr64(ir + rt::erstba, bus_of(mem_.erst));
    wr(ir + rt::imod, interrupt_moderation);
    wr(ir + rt::iman, bits::iman_ie | bits::iman_ip);
    for (auto& s : slots_)
      reset_slot(s); // (shutdown() released every transfer)
    addr_.fill(0);
    ring_free_ = L::rings == 32 ? ~0u : (1u << L::rings) - 1;
    pending_ = attach{};
    cmd_ = command{};
    barrier::dma_wmb(); // the rings and tables before the controller runs
    wr(op_ + op::usbcmd, bits::cmd_run | bits::cmd_inte | bits::cmd_hsee);
    if (!wait([&] { return !(rd(op_ + op::usbsts) & bits::sts_hch); }, reset_limit)) {
      wr(op_ + op::usbcmd, 0);
      dma.unmap_static(span);
      mapped_ = false;
      return std::unexpected(init_error::halt_timeout);
    }
    if (hcc_ & bits::hcc_ppc)
      for (unsigned p = 1; p <= ports_; ++p)
        wr(portsc(p), (rd(portsc(p)) & bits::portsc_preserve) | bits::portsc_pp);
    ready_ = true;
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] unsigned ports() const noexcept { return ports_; }
  [[nodiscard]] unsigned slots_enabled_limit() const noexcept { return slots_en_; }
  [[nodiscard]] unsigned scratchpads() const noexcept { return scratchpads_; }
  [[nodiscard]] unsigned context_bytes() const noexcept { return stride_; }
  // The USB major revision of root port `n` (2 or 3; 0 if no protocol capability names it).
  [[nodiscard]] unsigned port_major(unsigned n) const noexcept {
    return n >= 1 && n <= ports_ ? port_info_[n - 1].major : 0;
  }
  // The controller slot of USB address `a` (0: none), for diagnostics and tests.
  [[nodiscard]] std::uint8_t slot_of(std::uint8_t a) const noexcept {
    return a < addr_.size() && addr_[a] != 0 ? slots_[addr_[a] - 1].id : 0;
  }
  // Transfers on rings or waiting for their endpoint.
  [[nodiscard]] unsigned running() const noexcept {
    unsigned n = 0;
    for (const auto& s : slots_)
      n += static_cast<unsigned>(std::popcount(s.active));
    return n;
  }
  // The interrupt is pending (IMAN.IP): what a level-triggered line follows.
  [[nodiscard]] bool interrupt_pending() noexcept {
    return ready_ && (rd(rt_ + rt::interrupter + rt::iman) & bits::iman_ip) != 0;
  }

  // --- root ports (1 to ports()) -------------------------------------------------------------
  usb::port_status port(unsigned n) noexcept {
    if (!ready_ || n == 0 || n > ports_)
      return {};
    const std::uint32_t v = rd(portsc(n));
    usb::port_status s;
    s.connected = (v & bits::portsc_ccs) != 0;
    s.enabled = (v & bits::portsc_ped) != 0 && !(v & bits::portsc_pr);
    s.overcurrent = (v & bits::portsc_oca) != 0;
    s.speed = speed_of(n, bits::port_speed(v));
    return s;
  }
  // A reset starts with `on` (PR; on a USB 3 port a hot reset); the controller ends it
  // itself (PRC), so `off` does nothing. Every slot below the port is doomed, and the next
  // device at address 0 is the one on this port.
  void set_port_reset(unsigned n, bool on) noexcept {
    if (!ready_ || n == 0 || n > ports_ || !on)
      return;
    wr(portsc(n), (rd(portsc(n)) & bits::portsc_preserve) | bits::portsc_pr);
    doom([&](const slot& s) { return s.where.root_port == n; });
    pending_ = attach{true, path{static_cast<std::uint8_t>(n), 0, 0, -1, 0, 0, 0}};
  }
  port_view<host> root_port(unsigned n) noexcept { return {*this, n}; }

  // --- host_controller -------------------------------------------------------------------------
  void submit(usb::transfer& t) noexcept {
    ++stats_.transfers;
    q_.submit(t);
  }

  bool poll() noexcept {
    if (!ready_) {
      q_.fail_pending(io::error::closed);
      return q_.deliver();
    }
    bool progress = false;
    const std::uint32_t ir = rt_ + rt::interrupter;
    if (const std::uint32_t iman = rd(ir + rt::iman); iman & bits::iman_ip)
      wr(ir + rt::iman, bits::iman_ie | bits::iman_ip);
    const std::uint32_t sts = rd(op_ + op::usbsts);
    if (sts & bits::sts_w1c)
      wr(op_ + op::usbsts, sts & bits::sts_w1c);
    if (sts & (bits::sts_hse | bits::sts_hce)) {
      ++stats_.host_errors;
      fail_controller();
      q_.deliver();
      return true;
    }
    progress |= read_events();
    while (usb::transfer* t = q_.next()) {
      progress = true;
      bind(*t);
    }
    progress |= service();
    if (cmd_.active && clock_.now() - cmd_.issued > command_limit) {
      ++stats_.command_timeouts;
      fail_controller();
      q_.deliver();
      return true;
    }
    progress |= q_.reap_canceled();
    progress |= q_.deliver();
    return progress;
  }

  // Halts the controller (at most halt_limit), fails every transfer with closed, and gives
  // back the domain's mapping. init() brings it up again.
  void shutdown() noexcept {
    if (!ready_) {
      unmap_memory();
      return;
    }
    wr(rt_ + rt::interrupter + rt::iman, bits::iman_ip);
    halt_and_release();
    q_.deliver();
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
  // An endpoint's state (reset by assigning a fresh one), and the transfers waiting for
  // it (a list, which cannot be assigned).
  struct endpoint_state {
    usb::transfer* t = nullptr;
    std::int8_t ring = -1;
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
    std::uint16_t td_first = 0, td_count = 0;
    std::uint32_t moved = 0;
    io::result<std::size_t> result{std::size_t{0}};
  };
  struct endpoint : endpoint_state {
    intrusive_list<usb::transfer> waiting;
  };
  enum class slot_state : std::uint8_t { free, wanted, enabling, enabled, default_, addressed };
  struct config_map {
    std::uint8_t value = 0;               // bConfigurationValue, 0: none
    std::array<std::uint8_t, 32> iface{}; // by DCI: the interface, 0xff none
  };
  struct slot {
    slot_state st = slot_state::free;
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
    std::uint64_t at = 0;     // the TRB's bus address
    time::instant issued{};
  };
  enum : std::uint8_t { cfg_endpoint = 0, cfg_hub = 1, cfg_drop = 2 };
  struct port_protocol {
    std::uint8_t major = 0;
    std::uint8_t slot_type = 0;
    std::uint8_t psi_first = 0, psi_count = 0; // into psi_
  };

  // The controller's memory, in the domain: every structure aligned past what the
  // specification asks and placed so none crosses a 4 KiB page (or a 64 KiB line).
  struct alignas(4096) memory {
    trb events[event_trbs];
    alignas(64) std::uint64_t dcbaa[L::slots + 1];
    alignas(64) struct {
      std::uint64_t base;
      std::uint32_t size, reserved;
    } erst[1];
    alignas(64) trb commands[command_trbs];
    alignas(64) std::uint64_t scratch_array[L::scratchpads == 0 ? 1 : L::scratchpads];
    alignas(4096) std::byte input[4096];
    alignas(2048) std::byte device[L::slots][2048];
    alignas(1024) trb rings[L::rings][ring_trbs];
    alignas(4096) std::byte scratch[L::scratchpads == 0 ? 1 : L::scratchpads][page_bytes];
  };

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
  bool wait(F done, time::duration limit) noexcept {
    const time::instant end = clock_.now() + limit;
    for (std::uint32_t i = 0; i < wait_polls; ++i) {
      if (done())
        return true;
      if (clock_.now() >= end)
        return done();
    }
    return done();
  }

  std::uint64_t bus_of(const void* p) const noexcept {
    return base_ + static_cast<std::uint64_t>(static_cast<const std::byte*>(p) -
                                              reinterpret_cast<const std::byte*>(&mem_));
  }

  // The legacy support handoff (7.1.1) and the supported protocols (7.2).
  void read_extended_capabilities() noexcept {
    for (auto& p : port_info_)
      p = port_protocol{};
    psi_used_ = 0;
    std::uint32_t at = bits::xecp(hcc_);
    for (unsigned guard = 0; at != 0 && guard < 64; ++guard) {
      const std::uint32_t head = rd(at);
      const std::uint8_t id = head & 0xff;
      if (id == ext::legacy)
        take_ownership(at);
      else if (id == ext::protocol)
        read_protocol(at, head);
      const std::uint32_t next = ((head >> 8) & 0xff) * 4;
      at = next == 0 ? 0 : at + next;
    }
  }
  void take_ownership(std::uint32_t at) noexcept {
    const std::uint32_t v = rd(at);
    if (!(v & ext::bios_owned)) {
      wr(at, v | ext::os_owned);
    } else {
      wr(at, v | ext::os_owned);
      if (!wait([&] { return !(rd(at) & ext::bios_owned); }, reset_limit)) {
        ++stats_.handoff_timeouts; // as Linux does: take it anyway
        wr(at, (rd(at) & ~ext::bios_owned) | ext::os_owned);
      }
    }
    const std::uint32_t ctl = rd(at + 4);
    wr(at + 4, (ctl & ~ext::legctl_smi_enables) | ext::legctl_smi_status);
  }
  void read_protocol(std::uint32_t at, std::uint32_t head) noexcept {
    const std::uint8_t major = static_cast<std::uint8_t>(head >> 24);
    const std::uint32_t d2 = rd(at + 8);
    const unsigned first = d2 & 0xff, count = (d2 >> 8) & 0xff, psic = d2 >> 28;
    const std::uint8_t slot_type = rd(at + 12) & 0x1f;
    const std::uint8_t psi_first = static_cast<std::uint8_t>(psi_used_);
    for (unsigned i = 0; i < psic && psi_used_ < psi_.size(); ++i)
      psi_[psi_used_++] = parse_psi(rd(at + 16 + 4 * i));
    for (unsigned p = first; p < first + count && p <= max_ports; ++p)
      if (p >= 1)
        port_info_[p - 1] = {major, slot_type, psi_first,
                             static_cast<std::uint8_t>(psi_used_ - psi_first)};
  }
  usb::speed speed_of(unsigned n, unsigned psiv) const noexcept {
    const port_protocol& p = port_info_[n - 1];
    for (unsigned i = 0; i < p.psi_count; ++i)
      if (psi_[p.psi_first + i].value == psiv)
        return speed_of_rate(psi_[p.psi_first + i].bits_per_second);
    return default_speed(p.major, psiv);
  }

  // --- contexts --------------------------------------------------------------------------------
  std::uint32_t* ctx(std::byte* base, unsigned index) noexcept {
    return reinterpret_cast<std::uint32_t*>(base + std::size_t{index} * stride_);
  }
  std::byte* device_ctx(const slot& s) noexcept { return mem_.device[&s - slots_.data()]; }
  unsigned ep_state(slot& s, unsigned dci) noexcept {
    return ep_ctx::state(ctx(device_ctx(s), dci)[0]);
  }
  // The input context with the slot context of `s` (route, speed, port, TT, hub fields).
  void begin_input(slot& s, std::uint32_t drop, std::uint32_t add) noexcept {
    std::memset(mem_.input, 0, sizeof(mem_.input));
    std::uint32_t* control = ctx(mem_.input, 0);
    control[0] = drop;
    control[1] = add;
    unsigned entries = 1;
    for (unsigned d = 2; d < 32; ++d)
      if ((s.ep[d].configured && !(drop & (1u << d))) || (add & (1u << d)))
        entries = d;
    std::uint32_t* sc = ctx(mem_.input, 1);
    sc[0] = slot_ctx::dw0(s.where.route, s.psiv, s.mtt, s.hub, entries);
    sc[1] = slot_ctx::dw1(s.where.root_port, s.hub ? s.hub_ports : 0);
    const bool tt = s.speed == usb::speed::low || s.speed == usb::speed::full;
    sc[2] = slot_ctx::dw2(tt ? s.where.tt_slot : 0, tt ? s.where.tt_port : 0, s.ttt);
  }
  void input_endpoint(unsigned dci, const endpoint& e, std::uint64_t dequeue) noexcept {
    std::uint32_t* c = ctx(mem_.input, 1 + dci);
    const bool interrupt = e.type == ep_ctx::interrupt_in || e.type == ep_ctx::interrupt_out;
    c[0] = ep_ctx::dw0(e.interval);
    c[1] = ep_ctx::dw1(e.type, e.mps);
    c[2] = static_cast<std::uint32_t>(dequeue);
    c[3] = static_cast<std::uint32_t>(dequeue >> 32);
    const std::uint16_t average = e.type == ep_ctx::control ? 8 : interrupt ? 1024 : 3072;
    c[4] = ep_ctx::dw4(average, interrupt ? e.mps : 0);
  }

  // --- rings -----------------------------------------------------------------------------------
  bool take_ring(endpoint& e) noexcept {
    if (e.ring >= 0)
      return true;
    if (ring_free_ == 0) {
      ++stats_.no_ring;
      return false;
    }
    const unsigned r = static_cast<unsigned>(std::countr_zero(ring_free_));
    ring_free_ &= ~(1u << r);
    e.ring = static_cast<std::int8_t>(r);
    reset_ring(e);
    return true;
  }
  void reset_ring(endpoint& e) noexcept {
    trb* r = mem_.rings[e.ring];
    std::memset(static_cast<void*>(r), 0, sizeof(mem_.rings[0]));
    r[ring_trbs - 1].parameter = bus_of(r);
    r[ring_trbs - 1].control = ctl::type(trb_type::link) | ctl::toggle_cycle;
    e.enq = 0;
    e.cycle = true;
  }
  void free_ring(endpoint& e) noexcept {
    if (e.ring >= 0)
      ring_free_ |= 1u << e.ring;
    e.ring = -1;
  }
  std::uint64_t ring_at(const endpoint& e, unsigned i) const noexcept {
    return bus_of(&mem_.rings[e.ring][i]);
  }
  std::uint64_t dequeue_of(const endpoint& e) const noexcept {
    return ring_at(e, e.enq) | (e.cycle ? 1u : 0u);
  }
  // Writes `t` at the enqueue point (its cycle bit: the producer's, or the opposite for the
  // TD's first TRB, flipped last), passing the link TRB, which carries the chain bit when
  // it falls inside a chained run of TRBs (4.11.5.1). Returns the TRB's index.
  unsigned push(endpoint& e, trb t, bool first) noexcept {
    trb* r = mem_.rings[e.ring];
    const unsigned at = e.enq;
    const bool c = first ? !e.cycle : e.cycle;
    t.control = (t.control & ~ctl::cycle) | (c ? ctl::cycle : 0);
    r[at] = t;
    if (++e.enq == ring_trbs - 1) {
      trb& link = r[ring_trbs - 1];
      link.control = ctl::type(trb_type::link) | ctl::toggle_cycle | (t.control & ctl::chain) |
                     (e.cycle ? ctl::cycle : 0);
      e.enq = 0;
      e.cycle = !e.cycle;
    }
    return at;
  }

  void issue(trb t, std::uint8_t kind, int slot_index, unsigned dci,
             std::uint8_t variant) noexcept {
    trb& at = mem_.commands[cmd_enq_];
    at.parameter = t.parameter;
    at.status = t.status;
    barrier::dma_wmb(); // the TRB's other words before its cycle bit
    at.control = (t.control & ~ctl::cycle) | (cmd_cycle_ ? ctl::cycle : 0);
    cmd_ = command{true,
                   kind,
                   static_cast<std::int8_t>(slot_index),
                   static_cast<std::uint8_t>(dci),
                   variant,
                   bus_of(&at),
                   clock_.now()};
    if (++cmd_enq_ == command_trbs - 1) {
      trb& link = mem_.commands[command_trbs - 1];
      link.control = ctl::type(trb_type::link) | ctl::toggle_cycle | (cmd_cycle_ ? ctl::cycle : 0);
      cmd_enq_ = 0;
      cmd_cycle_ = !cmd_cycle_;
    }
    if (slot_index >= 0 && dci != 0)
      slots_[slot_index].ep[dci].cmd_busy = true;
    ++stats_.commands;
    barrier::dma_wmb(); // the command (and its input context) before the doorbell
    wr(db_, 0);
  }

  // --- binding a transfer to a slot and endpoint ------------------------------------------------
  static bool is_set_address(const usb::transfer& t) noexcept {
    return t.p->type == usb::transfer_type::control && t.setup.request_type == 0 &&
           t.setup.request == usb::request::set_address;
  }
  void fail(usb::transfer& t, io::error e) noexcept { q_.finish(t, std::unexpected(e)); }

  void bind(usb::transfer& t) noexcept {
    const usb::pipe& p = *t.p;
    const bool control = p.type == usb::transfer_type::control;
    if (p.max_packet == 0 || p.max_packet > (control ? 512 : 1024) || p.endpoint > 15 ||
        p.address > usb::max_address || p.type == usb::transfer_type::isochronous) {
      fail(t, io::error::invalid_argument);
      return;
    }
    int si = -1;
    if (p.address == 0) {
      si = default_slot();
      if (si < 0 && pending_.valid) {
        si = new_slot(pending_.where, p.speed);
        if (si < 0) {
          fail(t, io::error::no_buffer_space);
          return;
        }
        pending_.valid = false;
      }
    } else if (addr_[p.address] != 0 && !slots_[addr_[p.address] - 1].doomed) {
      si = addr_[p.address] - 1;
    }
    if (si < 0) {
      fail(t, io::error::not_connected);
      return;
    }
    slot& s = slots_[si];
    if (is_set_address(t) && (p.address != 0 || t.setup.value == 0 ||
                              t.setup.value > usb::max_address || t.setup.length != 0)) {
      fail(t, io::error::invalid_argument);
      return;
    }
    const unsigned dci = dci_of(p.endpoint, p.dir, p.type);
    endpoint& e = s.ep[dci];
    if (e.t != nullptr) {
      e.waiting.push_back(t);
      return;
    }
    activate(s, dci, t);
  }
  void activate(slot& s, unsigned dci, usb::transfer& t) noexcept {
    endpoint& e = s.ep[dci];
    e.t = &t;
    e.queued = e.done = e.mapped = e.short_seen = false;
    e.need_stop = e.need_reset = e.need_dequeue = e.need_hub = e.need_deconfigure = false;
    e.need_address = is_set_address(t);
    e.moved = 0;
    e.result = std::size_t{0};
    s.active |= 1u << dci;
  }
  // The slot of the device at address 0: one enabled for the last reset and not addressed.
  int default_slot() noexcept {
    for (unsigned i = 0; i < L::slots; ++i) {
      const slot& s = slots_[i];
      if (!s.doomed && s.st != slot_state::free && s.st != slot_state::addressed && s.address == 0)
        return static_cast<int>(i);
    }
    return -1;
  }
  int new_slot(const path& where, usb::speed spd) noexcept {
    // One device at address 0 at a time: an older one that never took an address goes.
    doom([&](const slot& s) { return s.st != slot_state::addressed; });
    for (unsigned i = 0; i < L::slots; ++i) {
      slot& s = slots_[i];
      if (s.st != slot_state::free)
        continue;
      reset_slot(s);
      s.st = slot_state::wanted;
      s.where = where;
      s.speed = spd;
      s.psiv = default_psiv(spd);
      if (where.route == 0 && where.root_port != 0) {
        const std::uint32_t v = rd(portsc(where.root_port));
        if (bits::port_speed(v) != 0)
          s.psiv = bits::port_speed(v);
      }
      return static_cast<int>(i);
    }
    ++stats_.no_slot;
    return -1;
  }
  void reset_slot(slot& s) noexcept {
    for (auto& e : s.ep) {
      VTR_ASSERT(e.t == nullptr && e.waiting.empty());
      free_ring(e);
      static_cast<endpoint_state&>(e) = endpoint_state{};
    }
    s.st = slot_state::free;
    s.id = 0;
    s.where = path{};
    s.address = 0;
    s.ep0_mps = 0;
    s.doomed = s.disabling = s.hub = s.mtt = false;
    s.hub_ports = s.ttt = s.dev_class = s.dev_protocol = 0;
    s.doom_error = io::error::not_connected;
    s.active = 0;
    s.maps = {};
    s.next_map = 0;
    s.config = nullptr;
  }

  // --- dooming and releasing slots -------------------------------------------------------------
  template <class F>
  void doom(F which, io::error why = io::error::not_connected) noexcept {
    bool more = true;
    while (more) { // a hub's children go with it
      more = false;
      for (auto& s : slots_) {
        if (s.st == slot_state::free || s.doomed)
          continue;
        const bool child = s.where.parent >= 0 && slots_[s.where.parent].doomed;
        if (child || which(s)) {
          s.doomed = true;
          s.doom_error = why;
          ++stats_.port_losses;
          if (s.address != 0 && addr_[s.address] == &s - slots_.data() + 1)
            addr_[s.address] = 0;
          more = true;
        }
      }
    }
  }
  // Every transfer of slot `s` completed with its doom error, its rings back, the record
  // free (its controller slot disabled already, or never enabled).
  void release(slot& s) noexcept {
    for (unsigned d = 1; d < 32; ++d) {
      endpoint& e = s.ep[d];
      if (e.t != nullptr) {
        e.done = true;
        e.result = std::unexpected(s.doom_error);
        e.need_stop = e.need_reset = e.need_dequeue = e.need_hub = e.need_deconfigure = false;
        e.need_address = false;
        e.cmd_busy = false;
        complete(s, d, false);
      }
      while (usb::transfer* w = e.waiting.pop_front())
        fail(*w, s.doom_error);
    }
    if (s.id != 0 && s.id <= L::slots)
      mem_.dcbaa[s.id] = 0;
    if (s.address != 0 && addr_[s.address] == &s - slots_.data() + 1)
      addr_[s.address] = 0;
    for (auto& c : slots_) // children lose their parent record
      if (c.where.parent == &s - slots_.data())
        c.where.parent = -1;
    reset_slot(s);
  }

  // The transfer on endpoint `dci` of `s` completes with its result; the next waiting one
  // takes the endpoint (`next`).
  void complete(slot& s, unsigned dci, bool next = true) noexcept {
    endpoint& e = s.ep[dci];
    usb::transfer* t = e.t;
    if (e.mapped)
      dma_->unmap(t->buffer,
                  e.in ? machine::dma_direction::from_device : machine::dma_direction::to_device);
    e.mapped = false;
    e.t = nullptr;
    e.queued = false;
    s.active &= ~(1u << dci);
    q_.finish(*t, std::move(e.result));
    if (next)
      if (usb::transfer* w = e.waiting.pop_front())
        activate(s, dci, *w);
  }

  // --- the work of a poll ----------------------------------------------------------------------
  bool service() noexcept {
    bool progress = false;
    for (unsigned i = 0; i < L::slots; ++i) {
      slot& s = slots_[i];
      if (s.st == slot_state::free)
        continue;
      if (s.doomed) {
        if (!s.disabling && (s.st == slot_state::wanted || s.id == 0) &&
            !(cmd_.active && cmd_.slot == static_cast<int>(i))) {
          release(s); // never enabled on the controller
          progress = true;
        }
        continue;
      }
      for (unsigned d = 1; d < 32; ++d) {
        endpoint& e = s.ep[d];
        e.waiting.for_each([&](usb::transfer& w) {
          if (w.cancel_requested) {
            intrusive_list<usb::transfer>::erase(w);
            q_.finish(w, std::unexpected(io::error::canceled));
            progress = true;
          }
        });
        if (e.t == nullptr)
          continue;
        if (e.t->cancel_requested && !e.done) {
          if (!e.queued && !e.cmd_busy) {
            e.done = true;
            e.result = std::unexpected(io::error::canceled);
            e.need_address = e.need_hub = e.need_deconfigure = false;
          } else if (e.queued && !e.need_stop && !e.cmd_busy) {
            e.need_stop = true;
            ++stats_.cancels;
          }
        }
        if (!e.done && !e.queued && !e.cmd_busy && !e.need_address && ready_to_queue(s, d)) {
          queue_td(s, d);
          progress = true;
        }
        if (e.done && !e.cmd_busy && !e.need_stop && !e.need_reset && !e.need_dequeue &&
            !e.need_hub && !e.need_deconfigure) {
          complete(s, d);
          progress = true;
        }
      }
    }
    if (!cmd_.active)
      progress |= next_command();
    return progress;
  }

  // Whether the endpoint can take a TD now (no command needed first).
  bool ready_to_queue(slot& s, unsigned dci) noexcept {
    const endpoint& e = s.ep[dci];
    const usb::pipe& p = *e.t->p;
    if (dci == 1) {
      if (s.st != slot_state::default_ && s.st != slot_state::addressed)
        return false;
      return s.st != slot_state::addressed || p.max_packet == s.ep0_mps;
    }
    return s.st == slot_state::addressed && e.configured && !e.stale && matches(s, e, p);
  }
  bool matches(const slot& s, const endpoint& e, const usb::pipe& p) const noexcept {
    return e.type == ep_ctx::type_of(p.type, p.dir) && e.mps == p.max_packet &&
           e.interval == ep_ctx::interval(p.type, s.speed, p.interval);
  }

  // Picks the next command: Disable Slot for doomed slots first, then each endpoint's
  // recovery, then what a waiting transfer needs. True if one was issued.
  bool next_command() noexcept {
    for (unsigned i = 0; i < L::slots; ++i) {
      slot& s = slots_[i];
      if (s.doomed && s.id != 0 && !s.disabling) {
        s.disabling = true;
        issue({0, 0, ctl::type(trb_type::disable_slot) | ctl::slot(s.id)}, trb_type::disable_slot,
              static_cast<int>(i), 0, 0);
        return true;
      }
    }
    for (unsigned i = 0; i < L::slots; ++i) {
      slot& s = slots_[i];
      if (s.st == slot_state::free || s.doomed)
        continue;
      for (unsigned d = 1; d < 32; ++d)
        if ((s.active & (1u << d)) && command_for(i, s, d))
          return true;
    }
    return false;
  }

  bool command_for(unsigned i, slot& s, unsigned d) noexcept {
    endpoint& e = s.ep[d];
    if (e.cmd_busy)
      return false;
    const int si = static_cast<int>(i);
    if (e.need_stop) {
      issue({0, 0, ctl::type(trb_type::stop_endpoint) | ctl::slot(s.id) | ctl::endpoint(d)},
            trb_type::stop_endpoint, si, d, 0);
      return true;
    }
    if (e.need_reset) {
      ++stats_.resets;
      issue({0, 0,
             ctl::type(trb_type::reset_endpoint) | ctl::slot(s.id) | ctl::endpoint(d) |
                 (e.reset_tsp ? ctl::tsp : 0)},
            trb_type::reset_endpoint, si, d, 0);
      return true;
    }
    if (e.need_dequeue) {
      ++stats_.dequeues;
      issue({dequeue_of(e), 0,
             ctl::type(trb_type::set_tr_dequeue) | ctl::slot(s.id) | ctl::endpoint(d)},
            trb_type::set_tr_dequeue, si, d, 0);
      return true;
    }
    if (e.need_hub) {
      begin_input(s, 0, 1);
      issue({bus_of(mem_.input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
            trb_type::configure_endpoint, si, d, cfg_hub);
      return true;
    }
    if (e.need_deconfigure) {
      std::uint32_t drop = 0;
      for (unsigned x = 2; x < 32; ++x)
        if (s.ep[x].configured && s.ep[x].t == nullptr)
          drop |= 1u << x;
      if (drop == 0) {
        e.need_deconfigure = false;
        return false;
      }
      begin_input(s, drop, 1);
      issue({bus_of(mem_.input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
            trb_type::configure_endpoint, si, d, cfg_drop);
      return true;
    }
    if (e.done || e.queued)
      return false;
    // What the transfer waits for.
    if (s.st == slot_state::wanted) {
      s.st = slot_state::enabling;
      const std::uint8_t type = port_info_[s.where.root_port - 1].slot_type;
      issue({0, 0, ctl::type(trb_type::enable_slot) | (std::uint32_t{type} << 16)},
            trb_type::enable_slot, si, 0, 0);
      return true;
    }
    if (s.st == slot_state::enabling)
      return false;
    const usb::pipe& p = *e.t->p;
    if (d == 1 && (e.need_address || s.st == slot_state::enabled)) {
      // Address Device: BSR=1 for the first transfer, BSR=0 for SET_ADDRESS.
      if (!take_ring(e)) {
        finish_now(s, d, io::error::no_buffer_space);
        return false;
      }
      const bool bsr = !e.need_address;
      s.ep0_mps = bsr ? default_max_packet0(s.speed, p.max_packet) : p.max_packet;
      e.type = ep_ctx::control;
      e.mps = s.ep0_mps;
      e.interval = 0;
      begin_input(s, 0, 3);
      input_endpoint(1, e, dequeue_of(e));
      issue({bus_of(mem_.input), 0,
             ctl::type(trb_type::address_device) | ctl::slot(s.id) | (bsr ? ctl::bsr : 0)},
            trb_type::address_device, si, d, bsr ? 1 : 0);
      return true;
    }
    if (d == 1 && s.st == slot_state::addressed && p.max_packet != s.ep0_mps) {
      ++stats_.evaluations;
      e.mps = p.max_packet;
      begin_input(s, 0, 2);
      input_endpoint(1, e, dequeue_of(e));
      issue({bus_of(mem_.input), 0, ctl::type(trb_type::evaluate_context) | ctl::slot(s.id)},
            trb_type::evaluate_context, si, d, 0);
      return true;
    }
    if (d >= 2 && s.st == slot_state::addressed &&
        (!e.configured || e.stale || !matches(s, e, p))) {
      const bool drop = e.configured;
      if (drop)
        ++stats_.reconfigurations;
      if (!take_ring(e)) {
        finish_now(s, d, io::error::no_buffer_space);
        return false;
      }
      reset_ring(e);
      e.type = ep_ctx::type_of(p.type, p.dir);
      e.mps = p.max_packet;
      e.interval = ep_ctx::interval(p.type, s.speed, p.interval);
      begin_input(s, drop ? 1u << d : 0, 1u | (1u << d));
      input_endpoint(d, e, dequeue_of(e));
      issue({bus_of(mem_.input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
            trb_type::configure_endpoint, si, d, cfg_endpoint);
      return true;
    }
    if (d >= 2 && s.st != slot_state::addressed)
      finish_now(s, d, io::error::not_connected); // no device behind this address yet
    return false;
  }
  void finish_now(slot& s, unsigned d, io::error why) noexcept {
    endpoint& e = s.ep[d];
    e.done = true;
    e.result = std::unexpected(why);
  }

  // --- TDs -------------------------------------------------------------------------------------
  void queue_td(slot& s, unsigned d) noexcept {
    endpoint& e = s.ep[d];
    usb::transfer& t = *e.t;
    const usb::pipe& p = *t.p;
    const bool control = p.type == usb::transfer_type::control;
    bool in = control ? t.setup.in() : p.dir == usb::direction::in;
    std::uint32_t length = 0;
    if (control) {
      length = t.setup.length;
      if (t.setup.length == 0)
        in = false;
      if (in ? t.buffer.tailroom() < length : t.buffer.size() != length) {
        finish_now(s, d, io::error::invalid_argument);
        return;
      }
    } else if (in) {
      length = usb::in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
      length = std::min(length, max_transfer - max_transfer % p.max_packet);
      if (length == 0) {
        finish_now(s, d, io::error::invalid_argument);
        return;
      }
    } else {
      length = t.buffer.size();
      if (length > max_transfer) {
        finish_now(s, d, io::error::invalid_argument);
        return;
      }
    }
    t.requested = length;
    std::uint64_t addr = 0;
    e.in = in;
    if (length > 0) {
      const auto a = dma_->map(t.buffer, in ? machine::dma_direction::from_device
                                            : machine::dma_direction::to_device);
      if (!a) {
        ++stats_.dma_map_failures;
        finish_now(s, d, io::error::no_buffer_space);
        return;
      }
      e.mapped = true;
      addr = a->value + (in ? t.buffer.size() : 0);
      if (!(hcc_ & bits::hcc_ac64) && addr + length > 0x1'0000'0000ull) {
        finish_now(s, d, io::error::invalid_argument);
        return;
      }
    }
    ++stats_.tds;
    // A control transfer is a Setup Stage TRB, a Data Stage (a Data TRB and Normal TRBs
    // chained to it) when there is data, and a Status Stage TRB (4.11.2.2).
    const unsigned chunks = control && length == 0 ? 0 : chunk_count(addr, length);
    const unsigned total = chunks + (control ? 2 : 0);
    bool first = true;
    e.td_first = e.enq;
    const auto put = [&](trb x) {
      const unsigned at = push(e, x, first);
      if (first)
        first_at_ = at;
      first = false;
    };
    if (control) {
      std::array<std::byte, 8> raw{};
      t.setup.encode(raw);
      trb setup{};
      std::memcpy(&setup.parameter, raw.data(), 8);
      setup.status = 8;
      setup.control = ctl::type(trb_type::setup) | ctl::idt |
                      (length == 0 ? ctl::trt_none
                       : in        ? ctl::trt_in
                                   : ctl::trt_out);
      put(setup);
    }
    std::uint32_t done_bytes = 0;
    for (unsigned c = 0; c < chunks; ++c) {
      const std::uint64_t at = addr + done_bytes;
      const std::uint32_t n =
          length == 0 ? 0
                      : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            length - done_bytes, max_trb_bytes - (at & (max_trb_bytes - 1))));
      done_bytes += n;
      const std::uint32_t left = length - done_bytes;
      trb x{at, transfer_status(n, (left + p.max_packet - 1) / p.max_packet), 0};
      const bool last = c + 1 == chunks;
      if (control && c == 0)
        x.control = ctl::type(trb_type::data) | (in ? ctl::dir_in : 0);
      else
        x.control = ctl::type(trb_type::normal);
      x.control |= ctl::isp;
      if (!last)
        x.control |= ctl::chain;
      if (!control && last)
        x.control |= ctl::ioc;
      put(x);
    }
    if (control) {
      const bool status_in = length == 0 || !in;
      put({0, 0, ctl::type(trb_type::status) | ctl::ioc | (status_in ? ctl::dir_in : 0)});
    }
    e.td_count = static_cast<std::uint16_t>(total);
    // The controller sees the TD once its first TRB's cycle bit is flipped.
    barrier::dma_rmb(); // what was read of an IN buffer before, before it goes back
    barrier::dma_wmb(); // the TD's other TRBs before its first cycle bit
    mem_.rings[e.ring][first_at_].control ^= ctl::cycle;
    e.queued = true;
    barrier::dma_wmb(); // the cycle bit before the doorbell
    wr(db_ + 4 * s.id, d);
  }
  static unsigned chunk_count(std::uint64_t addr, std::uint32_t length) noexcept {
    if (length == 0)
      return 1; // a zero-length OUT (or a control transfer's absent data stage)
    unsigned n = 0;
    for (std::uint64_t at = addr, end = addr + length; at < end; ++n)
      at = (at | (max_trb_bytes - 1)) + 1;
    return n;
  }
  // The position of ring index `i` in the endpoint's TD (counting link TRBs), or -1.
  int td_position(const endpoint& e, unsigned i) const noexcept {
    for (unsigned k = 0, at = e.td_first, n = 0; n < ring_trbs; ++n) {
      if (at == ring_trbs - 1) {
        at = 0;
        continue;
      }
      if (k == e.td_count)
        return -1;
      if (at == i)
        return static_cast<int>(k);
      ++k;
      ++at;
    }
    return -1;
  }
  // The data bytes of the TD's TRBs before position `pos`.
  std::uint32_t bytes_before(const endpoint& e, int pos) const noexcept {
    std::uint32_t sum = 0;
    for (unsigned k = 0, at = e.td_first; static_cast<int>(k) < pos;) {
      if (at == ring_trbs - 1) {
        at = 0;
        continue;
      }
      const trb& x = mem_.rings[e.ring][at];
      const std::uint8_t type = ctl::type_of(x.control);
      if (type == trb_type::normal || type == trb_type::data)
        sum += x.status & 0x1ffff;
      ++k;
      ++at;
    }
    return sum;
  }

  // --- events ----------------------------------------------------------------------------------
  bool read_events() noexcept {
    bool any = false;
    for (unsigned n = 0; n < event_trbs; ++n) {
      const trb& raw = mem_.events[ev_deq_];
      if (((raw.control & ctl::cycle) != 0) != ev_cycle_)
        break;
      barrier::dma_rmb(); // the cycle bit before the other words
      const trb copy = raw;
      any = true;
      if (++ev_deq_ == event_trbs) {
        ev_deq_ = 0;
        ev_cycle_ = !ev_cycle_;
      }
      on_event(parse_event(copy));
      if (!ready_)
        return true;
    }
    if (any) {
      barrier::dma_rmb(); // the events read before their slots are returned
      wr64(rt_ + rt::interrupter + rt::erdp, bus_of(&mem_.events[ev_deq_]) | bits::erdp_ehb);
    }
    return any;
  }

  void on_event(const event& ev) noexcept {
    switch (ev.kind) {
    case trb_type::transfer_event:
      on_transfer(ev);
      return;
    case trb_type::command_completion:
      on_command(ev);
      return;
    case trb_type::port_status_change:
      if (ev.port == 0 || ev.port > ports_) {
        ++stats_.stray_events;
        return;
      }
      on_port(ev.port);
      return;
    case trb_type::host_controller_event:
      if (ev.code == cc::event_ring_full)
        ++stats_.event_ring_full;
      else
        ++stats_.unknown_events;
      return;
    default:
      ++stats_.unknown_events;
      return;
    }
  }

  slot* by_id(std::uint8_t id) noexcept {
    if (id == 0)
      return nullptr;
    for (auto& s : slots_)
      if (s.st != slot_state::free && s.id == id)
        return &s;
    return nullptr;
  }

  void on_transfer(const event& ev) noexcept {
    slot* s = by_id(ev.slot);
    if (s == nullptr || ev.endpoint == 0 || ev.event_data) {
      ++stats_.stray_events;
      return;
    }
    endpoint& e = s->ep[ev.endpoint];
    if (e.t == nullptr || !e.queued || e.done || e.ring < 0) {
      ++stats_.stray_events;
      return;
    }
    const std::uint64_t r0 = ring_at(e, 0);
    if (ev.pointer < r0 || ev.pointer >= r0 + ring_trbs * sizeof(trb) || (ev.pointer - r0) % 16) {
      ++stats_.stray_events;
      return;
    }
    const unsigned idx = static_cast<unsigned>((ev.pointer - r0) / 16);
    const int pos = td_position(e, idx);
    if (pos < 0) {
      ++stats_.stray_events;
      return;
    }
    const trb& x = mem_.rings[e.ring][idx];
    const std::uint8_t type = ctl::type_of(x.control);
    const std::uint32_t len = x.status & 0x1ffff;
    const usb::transfer& t = *e.t;
    const bool control = t.p->type == usb::transfer_type::control;
    const bool last = pos + 1 == e.td_count;
    switch (ev.code) {
    case cc::success:
    case cc::short_packet: {
      const bool data = type == trb_type::normal || type == trb_type::data;
      if (ev.code == cc::short_packet)
        ++stats_.short_packets;
      const std::uint32_t residue = std::min(ev.residue, len);
      if (data && (ev.code == cc::short_packet || last)) {
        e.moved = bytes_before(e, pos) + (len - residue);
        e.short_seen = ev.code == cc::short_packet;
      }
      if (control && !last)
        return; // the status stage's event ends the TD
      if (!control && !last && ev.code != cc::short_packet)
        return; // a success on a TRB before the last: not the TD's end
      if (control && !e.short_seen)
        e.moved = t.setup.length;
      else if (!control && !e.short_seen && !data)
        e.moved = t.requested;
      td_done(*s, ev.endpoint, std::size_t{e.moved});
      return;
    }
    case cc::stopped:
    case cc::stopped_length_invalid:
    case cc::stopped_short_packet:
      e.done = true;
      e.result = std::unexpected(io::error::canceled);
      return;
    case cc::stall:
      ++stats_.stalls;
      halted(e, io::error::unsupported, false);
      return;
    case cc::babble:
      ++stats_.babble;
      halted(e, io::error::message_too_long, true);
      return;
    case cc::transaction:
    case cc::split_transaction:
      ++stats_.transaction_errors;
      halted(e, io::error::io_failure, true);
      return;
    default:
      // TRB, data buffer, resource and other errors: stop the endpoint, then move past.
      ++stats_.other_errors;
      e.done = true;
      e.result = std::unexpected(io::error::io_failure);
      e.need_stop = true;
      e.need_dequeue = true;
      return;
    }
  }
  void halted(endpoint& e, io::error why, bool keep_toggle) noexcept {
    e.done = true;
    e.result = std::unexpected(why);
    e.need_stop = false; // a halted endpoint is not stopped
    e.need_reset = true;
    e.reset_tsp = keep_toggle;
    e.need_dequeue = true;
  }

  // A TD that ended well: the lease committed and handed back after what the request
  // means for the controller's view of the device.
  void td_done(slot& s, unsigned d, std::size_t moved) noexcept {
    endpoint& e = s.ep[d];
    usb::transfer& t = *e.t;
    e.done = true;
    if (e.need_stop) // a stop asked for lost the race: the data is delivered
      e.need_stop = false;
    if (e.mapped)
      dma_->unmap(t.buffer,
                  e.in ? machine::dma_direction::from_device : machine::dma_direction::to_device);
    e.mapped = false;
    const bool control = t.p->type == usb::transfer_type::control;
    if (e.in) {
      const std::uint32_t cap = control
                                    ? std::min<std::uint32_t>(t.setup.length, t.buffer.tailroom())
                                    : t.buffer.tailroom();
      moved = std::min<std::size_t>(moved, cap);
      t.buffer.commit(static_cast<std::uint32_t>(moved));
    }
    e.result = moved;
    if (control)
      snoop(s, e, t, moved);
  }

  // What a completed control request changes in the controller's view (header).
  void snoop(slot& s, endpoint& e, const usb::transfer& t, std::size_t moved) noexcept {
    const usb::setup_packet& r = t.setup;
    const auto data = t.buffer.bytes().last(std::min<std::size_t>(moved, t.buffer.size()));
    const std::uint8_t type = static_cast<std::uint8_t>(r.value >> 8);
    if (r.request_type == usb::request_type::in && r.request == usb::request::get_descriptor) {
      if (type == usb::descriptor::device && data.size() >= 7) {
        s.dev_class = std::to_integer<std::uint8_t>(data[4]);
        s.dev_protocol = std::to_integer<std::uint8_t>(data[6]);
      } else if (type == usb::descriptor::configuration) {
        read_config_map(s, data);
      }
      return;
    }
    if (r.request_type == (usb::request_type::in | usb::request_type::class_) &&
        r.request == usb::request::get_descriptor && type == usb::descriptor::hub) {
      if (const auto h = usb::parse_hub_descriptor(data)) {
        s.hub_ports = h->ports;
        s.ttt = static_cast<std::uint8_t>((h->characteristics >> 5) & 3);
        s.mtt = s.speed == usb::speed::high && s.dev_protocol == 2;
        s.hub = true; // what the Configure Endpoint below tells the controller
        e.need_hub = true;
      }
      return;
    }
    if (r.request_type == usb::request_type::to_device &&
        r.request == usb::request::set_configuration) {
      s.config = nullptr;
      for (const auto& m : s.maps)
        if (m.value != 0 && m.value == (r.value & 0xff))
          s.config = &m;
      mark_stale(s, [](unsigned) { return true; });
      e.need_deconfigure = true;
      return;
    }
    if (r.request_type == usb::request_type::to_interface &&
        r.request == usb::request::set_interface) {
      const auto iface = static_cast<std::uint8_t>(r.index);
      const config_map* m = s.config;
      mark_stale(s, [&](unsigned d) { return m == nullptr || m->iface[d] == iface; });
      return;
    }
    if (r.request_type == usb::request_type::to_endpoint &&
        r.request == usb::request::clear_feature && r.value == usb::feature_endpoint_halt) {
      const std::uint8_t a = static_cast<std::uint8_t>(r.index);
      const unsigned d = dci_of(a & 0x0f, (a & 0x80) ? usb::direction::in : usb::direction::out,
                                usb::transfer_type::bulk);
      mark_stale(s, [&](unsigned x) { return x == d; });
      return;
    }
    const std::uint8_t to_port = usb::request_type::class_ | usb::request_type::to_other;
    if (r.request_type == to_port && s.dev_class == usb::class_hub && r.index >= 1 &&
        r.index <= 15) {
      const auto port = static_cast<std::uint8_t>(r.index);
      const bool reset =
          r.request == usb::request::set_feature && r.value == usb::hub_feature::port_reset;
      const bool disable =
          r.request == usb::request::clear_feature && r.value == usb::hub_feature::port_enable;
      if (!reset && !disable)
        return;
      const int me = static_cast<int>(&s - slots_.data());
      doom([&](const slot& c) { return c.where.parent == me && c.where.parent_port == port; });
      if (reset)
        expect_behind(s, me, port);
    }
  }
  // The next device at address 0 is behind port `port` of hub `s`.
  void expect_behind(const slot& s, int me, std::uint8_t port) noexcept {
    if (s.where.tier >= 5) {
      ++stats_.no_route;
      pending_ = attach{};
      return;
    }
    path w;
    w.root_port = s.where.root_port;
    w.route = s.where.route | (std::uint32_t{port} << (4 * s.where.tier));
    w.tier = static_cast<std::uint8_t>(s.where.tier + 1);
    w.parent = static_cast<std::int8_t>(me);
    w.parent_port = port;
    if (s.speed == usb::speed::high) {
      w.tt_slot = s.id;
      w.tt_port = port;
    } else {
      w.tt_slot = s.where.tt_slot;
      w.tt_port = s.where.tt_port;
    }
    pending_ = attach{true, w};
  }
  template <class F>
  void mark_stale(slot& s, F which) noexcept {
    for (unsigned d = 2; d < 32; ++d)
      if (s.ep[d].configured && !s.ep[d].stale && which(d)) {
        s.ep[d].stale = true;
        ++stats_.stale_marks;
      }
  }
  // The endpoints of a configuration descriptor, by DCI, with their interface (kept for
  // the last two configurations read, matched by value at SET_CONFIGURATION).
  void read_config_map(slot& s, std::span<const std::byte> data) noexcept {
    const auto head = usb::parse_configuration_header(data);
    if (!head || head->total_length != data.size())
      return;
    config_map m;
    m.value = head->value;
    m.iface.fill(0xff);
    usb::descriptor_walker w(data);
    std::uint8_t iface = 0xff;
    while (const auto v = w.next()) {
      if (const auto i = usb::parse_interface(*v))
        iface = i->number;
      else if (v->type == usb::descriptor::endpoint && v->bytes.size() >= 7) {
        const std::uint8_t a = std::to_integer<std::uint8_t>(v->bytes[2]);
        if ((a & 0x0f) != 0)
          m.iface[dci_of(a & 0x0f, (a & 0x80) ? usb::direction::in : usb::direction::out,
                         usb::transfer_type::bulk)] = iface;
      }
    }
    for (auto& old : s.maps)
      if (old.value == m.value) {
        old = m;
        return;
      }
    s.maps[s.next_map] = m;
    s.next_map = static_cast<std::uint8_t>((s.next_map + 1) % s.maps.size());
    if (s.config != nullptr && s.config->value != s.maps[0].value &&
        s.config->value != s.maps[1].value)
      s.config = nullptr;
  }

  void on_command(const event& ev) noexcept {
    if (!cmd_.active || ev.pointer != cmd_.at) {
      ++stats_.stray_events;
      return;
    }
    const command c = cmd_;
    cmd_.active = false;
    const bool ok = ev.code == cc::success;
    if (!ok)
      ++stats_.command_failures;
    if (c.slot < 0)
      return;
    slot& s = slots_[c.slot];
    endpoint* e = c.dci != 0 ? &s.ep[c.dci] : nullptr;
    if (e != nullptr)
      e->cmd_busy = false;
    switch (c.kind) {
    case trb_type::enable_slot:
      if (ok && ev.slot >= 1 && ev.slot <= slots_en_ && by_id(ev.slot) == nullptr) {
        s.id = ev.slot;
        s.st = slot_state::enabled;
        ++stats_.slots_enabled;
        std::memset(device_ctx(s), 0, sizeof(mem_.device[0]));
        mem_.dcbaa[s.id] = bus_of(device_ctx(s));
      } else {
        if (ok) // an ID this driver cannot use: give it back... it has no record to match
          ++stats_.stray_events;
        else
          ++stats_.no_slot;
        s.doom_error = io::error::no_buffer_space;
        s.doomed = true;
        s.st = slot_state::wanted;
      }
      return;
    case trb_type::disable_slot:
      ++stats_.slots_disabled;
      release(s);
      return;
    case trb_type::address_device:
      if (c.variant == 1) { // BSR=1
        if (ok) {
          s.st = slot_state::default_;
          e->configured = true;
        } else {
          finish_now(s, 1, io::error::not_connected);
          s.doomed = true;
        }
        return;
      }
      if (ok) {
        const std::uint8_t a = static_cast<std::uint8_t>(e->t->setup.value);
        if (addr_[a] != 0 && addr_[a] != c.slot + 1) // the address's old owner goes
          doom([&](const slot& o) { return &o == &slots_[addr_[a] - 1]; });
        s.st = slot_state::addressed;
        s.address = a;
        addr_[a] = static_cast<std::uint8_t>(c.slot + 1);
        e->configured = true;
        e->need_address = false;
        e->done = true;
        e->result = std::size_t{0};
      } else {
        e->need_address = false;
        finish_now(s, 1,
                   ev.code == cc::transaction ? io::error::io_failure : io::error::not_connected);
      }
      return;
    case trb_type::evaluate_context:
      if (ok)
        s.ep0_mps = e->mps;
      else
        finish_now(s, 1, io::error::io_failure);
      return;
    case trb_type::configure_endpoint:
      on_configured(s, *e, c, ok, ev.code);
      return;
    case trb_type::stop_endpoint:
      e->need_stop = false;
      if (!ok && ev.code == cc::context_state && ep_state(s, c.dci) == ep_ctx::halted) {
        e->need_reset = true;
        e->reset_tsp = false;
      }
      if (!e->done) { // the TD did not finish first: it ends here
        e->done = true;
        e->result = std::unexpected(io::error::canceled);
      }
      e->need_dequeue = true;
      return;
    case trb_type::reset_endpoint:
      e->need_reset = false;
      if (!ok && ev.code != cc::context_state)
        fallback(*e);
      return;
    case trb_type::set_tr_dequeue:
      e->need_dequeue = false;
      if (!ok)
        fallback(*e);
      return;
    default:
      return;
    }
  }
  void on_configured(slot& s, endpoint& e, const command& c, bool ok, std::uint8_t code) noexcept {
    if (c.variant == cfg_hub) {
      e.need_hub = false;
      if (ok) {
        ++stats_.hub_updates;
      } else {
        s.hub = s.mtt = false;
        s.hub_ports = 0;
        e.result = std::unexpected(io::error::io_failure);
      }
      return;
    }
    if (c.variant == cfg_drop) {
      e.need_deconfigure = false;
      for (unsigned x = 2; x < 32; ++x) {
        endpoint& o = s.ep[x];
        if (o.configured && o.t == nullptr) {
          if (ok) {
            o.configured = false;
            free_ring(o);
          } else {
            o.stale = true;
          }
        }
      }
      return;
    }
    if (ok) {
      e.configured = true;
      e.stale = false;
      return;
    }
    e.configured = false;
    free_ring(e);
    finish_now(s, c.dci,
               code == cc::bandwidth || code == cc::resource ? io::error::no_buffer_space
                                                             : io::error::io_failure);
  }
  // A recovery command failed: the endpoint is dropped and added before its next use.
  void fallback(endpoint& e) noexcept {
    ++stats_.recovery_fallbacks;
    if (e.configured)
      e.stale = true;
  }

  void on_port(unsigned n) noexcept {
    ++stats_.port_changes;
    const std::uint32_t v = rd(portsc(n));
    if (v & bits::portsc_changes)
      wr(portsc(n), (v & bits::portsc_preserve) | (v & bits::portsc_changes));
    const bool usable = (v & bits::portsc_ccs) && (v & bits::portsc_ped);
    if (!usable && !(v & bits::portsc_pr))
      doom([&](const slot& s) { return s.where.root_port == n; });
  }

  // --- the end ---------------------------------------------------------------------------------
  void fail_controller() noexcept { halt_and_release(); }
  void halt_and_release() noexcept {
    wr(op_ + op::usbcmd, rd(op_ + op::usbcmd) & ~(bits::cmd_run | bits::cmd_inte));
    if (!wait([&] { return (rd(op_ + op::usbsts) & bits::sts_hch) != 0; }, halt_limit))
      ++stats_.halt_timeouts;
    ready_ = false;
    for (auto& s : slots_)
      if (s.st != slot_state::free) {
        s.doom_error = io::error::closed;
        release(s);
      }
    q_.fail_pending(io::error::closed);
    pending_ = attach{};
    cmd_ = command{};
    unmap_memory();
  }
  void unmap_memory() noexcept {
    if (mapped_)
      dma_->unmap_static(
          std::span<const std::byte>(reinterpret_cast<const std::byte*>(&mem_), sizeof(mem_)));
    mapped_ = false;
  }

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  time::clock_ref clock_{null_clock_};
  std::uint32_t op_ = 0, rt_ = 0, db_ = 0, hcc_ = 0;
  unsigned slots_en_ = 0, ports_ = 0, scratchpads_ = 0, stride_ = 32;
  std::uint64_t base_ = 0;
  bool mapped_ = false, ready_ = false;
  std::array<port_protocol, max_ports> port_info_{};
  std::array<psi, 32> psi_{};
  unsigned psi_used_ = 0;
  unsigned cmd_enq_ = 0, ev_deq_ = 0, first_at_ = 0;
  bool cmd_cycle_ = true, ev_cycle_ = true;
  command cmd_{};
  attach pending_{};
  std::uint32_t ring_free_ = 0;
  std::array<slot, L::slots> slots_{};
  std::array<std::uint8_t, usb::max_address + 1> addr_{}; // slot record + 1, by USB address
  usb::transfer_queue q_;
  host_stats stats_{};
  memory mem_{};

  struct null_clock {
    time::instant now() noexcept { return {}; }
  };
  static inline null_clock null_clock_{};
};

} // namespace vtr::xhci
