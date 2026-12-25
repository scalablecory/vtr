// A register-level model of an xHCI controller, for the driver's tests and a program's own. Not for
// images. Written from the eXtensible Host Controller Interface 1.2 specification: the capability,
// operational, runtime and doorbell registers, two supported-protocol capabilities (USB 3 ports
// first, then USB 2, as QEMU's qemu-xhci) and optionally legacy support; the command ring, one
// event ring through ERST, the DCBAA, scratchpads, device and input contexts (32- or 64-byte), and
// transfer rings with link TRBs and cycle bits, all in memory the driver mapped. Devices are
// usb::testing functions on root ports and behind hub_models (route strings).
//
// Commands run when doorbell 0 is written (never with `hang_commands`). Transfers move one
// packet per running endpoint per step(); a control transfer moves as a whole in one step.
// The model checks what a controller would refuse or what would go wrong on a bus, and
// records it in `violations`:
//  - every access to memory lies inside a live mapping of the driver's domain;
//  - TRBs: a buffer across a 64 KiB line, a Setup TRB without IDT or not 8 bytes, a
//    Transfer Type or direction that disagrees with the request, an unknown type;
//  - contexts: Address Device without A0 and A1, a speed or EP0 packet size that is not
//    the device's, a device behind a hub whose slot is not a hub (Hub, Number of Ports),
//    a full- or low-speed device behind a high-speed hub without its TT fields, Context
//    Entries below an added endpoint, an endpoint added that is enabled and not dropped,
//    two slots for one device;
//  - SET_ADDRESS sent through a transfer ring (the controller's to send);
//  - an event ring that overflows (the driver did not consume it).
// Data toggles: the model keeps the controller's sequence state per endpoint (DATA0
// after Configure Endpoint adds it and after Reset Endpoint without TSP) and the device's
// (DATA0 after SET_CONFIGURATION, SET_INTERFACE for that interface's endpoints, and
// CLEAR_FEATURE(ENDPOINT_HALT)); a packet whose toggle disagrees is lost, as on a bus,
// and counted in `toggle_mismatches`.
// Faults: `hang_commands`, `fail_next` (a completion code for the next command of a type),
// `cnr_sticks`, `hcrst_sticks`, `halt_sticks` (HCHalted stays; the controller, if it runs,
// goes on), `bios_keeps`, `strict_stop` (Context State
// Error for Stop Endpoint on an endpoint that is not running; QEMU's is lenient), `late`
// (an endpoint that starts later than its doorbell: late_start.hpp, from Linux's notes),
// `trailing_success` (an extra success event after a short packet mid-TD),
// `babble_next_control`, `error_next_packet`, host_error(), inject() of any event TRB.
//
// The model encodes the same reading of the specification as the driver; the independent check
// is QEMU's qemu-xhci (the kernel_xhci_*_qemu tests). No hardware has been one yet.
#pragma once

#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/xhci/spec.hpp>
#include <vtr/xhci/testing/host_dma.hpp>
#include <vtr/xhci/testing/late_start.hpp>

namespace vtr::xhci::testing {

using usb::testing::bytes;
using usb::testing::function;
using usb::testing::reply;

// How the simulated controller is built.
struct sim_options {
  unsigned usb3_ports = 4, usb2_ports = 4; // xHCI ports 1..usb3, then the USB 2 ones
  unsigned slots = 32, interrupters = 4, scratchpads = 0;
  bool csz = false, ac64 = true, ppc = false, legacy = false;
  std::uint16_t version = 0x0110;
  std::uint32_t pagesize = 1;
  bool custom_psi = false; // USB 2 PSIVs 1, 2, 3 renumbered 5 (FS), 6 (LS), 7 (HS)
  unsigned cnr_reads = 3;  // reads of USBSTS before CNR clears after a reset
};

// The simulated controller (above): the driver gets its bus(), and the test plugs functions in.
class sim_xhci {
public:
  using options = sim_options;
  static constexpr std::uint32_t caplength = 0x80, runtime = 0x2000, doorbells = 0x3000;
  static constexpr std::uint32_t xecp = 0x40, window = 0x4000; // `window`: the BAR's size

  // Faults.
  bool hang_commands = false;
  bool cnr_sticks = false, hcrst_sticks = false, halt_sticks = false, bios_keeps = false;
  bool bus_master = true; // PCI's bit: without it the controller works on nothing in memory
  bool strict_stop = true;
  late_start late; // endpoints that start later than their doorbell
  bool trailing_success = false;
  bool babble_next_control = false;
  unsigned error_next_packet = 0;
  std::map<std::uint8_t, std::uint8_t> fail_next; // command TRB type -> completion code

  // What the model saw.
  std::vector<std::string> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_; // a dma_wmb before each doorbell (tests only)
#endif
  unsigned faults = 0; // register accesses the controller would not accept
  unsigned toggle_mismatches = 0, events_posted = 0, commands = 0, doorbells_rung = 0;
  std::map<std::uint8_t, unsigned> command_counts;             // by TRB type
  std::vector<std::pair<std::uint8_t, bool>> address_commands; // (slot, BSR)

  sim_xhci(host_dma& dma, options chosen = {});

  // The registers, as the driver's bus.
  struct bus_type {
    sim_xhci* m;
    template <class T>
    T read(std::uint32_t off) noexcept;
    template <class T>
    void write(std::uint32_t off, T value) noexcept;
  };
  bus_type bus() noexcept { return {this}; }

  // --- the bus side ----------------------------------------------------------------------------
  // Ports are 1-based (xHCI numbering: 1..usb3_ports are USB 3).
  // (The tests have no RTTI: the model learns which functions are hubs and which describe
  // themselves through these.)
  void attach(unsigned number, usb::testing::hub_model* hub);
  void attach(unsigned number, usb::testing::standard_function* device);
  // Plugs `device` into port `number` of `hub` (which sees a connection change).
  void plug(usb::testing::hub_model& hub, std::uint8_t number,
            usb::testing::standard_function* device);
  void plug(usb::testing::hub_model& hub, std::uint8_t number, usb::testing::hub_model* device);
  void attach_function(unsigned number, function* device);
  void detach(unsigned number);
  [[nodiscard]] bool port_enabled(unsigned number) const { return ports_[number - 1].ped; }
  void disable_port(unsigned number);
  void host_error() { usbsts_ |= bits::sts_hse; }
  // Writes `event` into the event ring as the controller would (its cycle bit set to the
  // producer's) and raises the interrupt.
  void inject(trb event) { post(event); }

  // It is as when its power came on; what is plugged in stays.
  void power_on() {
    hard_reset();
    cnr_left_ = o_.cnr_reads;
  }

  [[nodiscard]] bool irq() const noexcept;
  // Whether an event makes it send its interrupt.
  [[nodiscard]] bool interrupts_on() const noexcept {
    return (iman_ & bits::iman_ie) != 0 && (usbcmd_ & bits::cmd_inte) != 0;
  }
  [[nodiscard]] bool running() const noexcept { return !(usbsts_ & bits::sts_hch); }
  [[nodiscard]] std::uint32_t config_register() const noexcept { return config_; }
  [[nodiscard]] std::uint64_t dcbaap() const noexcept { return dcbaap_; }
  [[nodiscard]] std::uint32_t usbcmd() const noexcept { return usbcmd_; }
  [[nodiscard]] std::uint32_t iman() const noexcept { return iman_; }
  [[nodiscard]] bool os_owned() const noexcept { return os_owned_; }
  [[nodiscard]] bool smi_off() const noexcept { return (legctl_ & ext::legctl_smi_enables) == 0; }
  [[nodiscard]] unsigned slots_in_use() const noexcept;
  // The model's view of a slot (1-based ID).
  struct slot_view {
    bool enabled = false, hub = false, mtt = false;
    unsigned state = 0, ports = 0, root_port = 0, tt_slot = 0, tt_port = 0;
    std::uint32_t route = 0;
  };
  [[nodiscard]] slot_view slot(unsigned id) const;
  [[nodiscard]] unsigned endpoint_state(unsigned id, unsigned dci) const;
  // The endpoint's dequeue pointer (the TRB it works on next or now).
  [[nodiscard]] std::uint64_t dequeue(unsigned id, unsigned dci) const;
  // Ends `hang_commands` and runs what waits on the command ring (as a doorbell would).
  void release_commands();
  [[nodiscard]] bool endpoint_enabled(unsigned id, unsigned dci) const;

  // One packet on every running endpoint, reset completions; true if anything moved.
  bool step();

private:
  struct port {
    function* f = nullptr;
    bool usb3 = false;
    bool ccs = false, ped = false, pp = false, pr = false, resetting = false;
    bool csc = false, pec = false, prc = false;
  };
  struct endpoint {
    unsigned state = ep_ctx::disabled;
    std::uint8_t type = 0;
    std::uint16_t mps = 0;
    std::uint64_t deq = 0;
    bool ccs = true, kicked = false;
    bool host_toggle = false;
    std::uint8_t halt_code = 0; // what halted it
    std::uint32_t off = 0;      // bytes done in the TRB at deq (bulk and interrupt)
    bool started = false;       // a TD is in progress
  };
  struct slot_state {
    bool enabled = false;
    unsigned state = slot_ctx::enabled;
    std::uint64_t ctx = 0; // the output device context
    function* f = nullptr;
    unsigned root_port = 0, psiv = 0, ports = 0, tt_slot = 0, tt_port = 0, entries = 0;
    std::uint32_t route = 0;
    bool hub = false, mtt = false;
    std::array<endpoint, 32> ep{};
  };

  void violation(std::string s) { violations.push_back(std::move(s)); }
  unsigned stride() const { return o_.csz ? 64 : 32; }

  // --- memory ----------------------------------------------------------------------------------
  template <class T>
  T load(std::uint64_t a);
  template <class T>
  void store(std::uint64_t a, T v);
  trb load_trb(std::uint64_t a) { return load<trb>(a); }
  void store_bytes(std::uint64_t a, std::span<const std::byte> b);
  bytes load_bytes(std::uint64_t a, std::size_t n);

  // --- registers -------------------------------------------------------------------------------
  void hard_reset();
  std::uint32_t ext_read(std::uint32_t off);
  void ext_write(std::uint32_t off, std::uint32_t v);
  unsigned psiv_of(const function& f) const;
  std::uint32_t portsc_value(unsigned n) const;

  std::uint32_t read32(std::uint32_t off);

  void write32(std::uint32_t off, std::uint32_t v);

  void write_usbcmd(std::uint32_t v);
  bool check_scratchpads();

  void write_portsc(unsigned n, std::uint32_t v);
  void port_event(unsigned n);

  // --- events ----------------------------------------------------------------------------------
  void start_event_ring();
  void post(trb t);
  void transfer_event(unsigned id, unsigned dci, std::uint64_t ptr, std::uint8_t code,
                      std::uint32_t residue);
  void completion(std::uint64_t ptr, std::uint8_t code, unsigned id);

  // --- commands --------------------------------------------------------------------------------
  void ring_doorbell(unsigned target, unsigned value);
  void start(unsigned id, unsigned dci);
  void run_commands();
  std::uint8_t execute(std::uint8_t type, const trb& t, std::uint8_t& id);

  // The input context's slot and endpoint dwords (index 0: input control).
  std::array<std::uint32_t, 5> input_dwords(std::uint64_t in, unsigned index);
  // The function a slot context names (root port and route string), if reachable.
  function* find(unsigned root_port, std::uint32_t route);
  // The enabled slot (other than `self`) whose path is the hub above route `route`.
  slot_state* parent_hub(unsigned self, unsigned root_port, std::uint32_t route,
                         unsigned& hub_port);
  std::uint8_t address_device(std::uint8_t id, std::uint64_t in, bool bsr);
  std::uint8_t configure(std::uint8_t id, std::uint64_t in, bool dc);
  std::uint8_t evaluate(std::uint8_t id, std::uint64_t in);
  void write_slot(unsigned id);
  void write_endpoint(unsigned id, unsigned dci);

  // --- transfers -------------------------------------------------------------------------------
  // The TRB at `e.deq`, following link TRBs; false if the controller owns none there.
  bool current(endpoint& e, trb& t);
  // The TD's TRBs from e.deq on (through links), up to the first without CH.
  struct td_trb {
    std::uint64_t at;
    trb t;
  };
  std::vector<td_trb> gather(endpoint& e, bool control);
  // Moves e.deq past the TD whose TRBs are `td` (to the TRB after the last, through links).
  void skip_past(endpoint& e, const std::vector<td_trb>& td);
  void check_trb(const trb& t);
  void halt(unsigned id, unsigned d, std::uint64_t at, std::uint8_t code);
  function* reached(unsigned id);
  bool& device_toggle(function* f, unsigned d) { return dev_toggle_[{f, d}]; }

  bool run_endpoint(unsigned id, unsigned d);

  bool run_control(unsigned id, endpoint& e);
  // What a request resets on the device: its endpoints' toggles (USB 2.0 9.4.5, 9.1.1.5).
  void snoop_toggles(function* f, const usb::setup_packet& s);
  std::vector<unsigned> interface_endpoints(function* f, std::uint8_t iface);

  // One packet of the bulk or interrupt TD at e.deq.
  bool run_packet(unsigned id, unsigned d, endpoint& e, const trb& t);
  void advance_full(unsigned id, unsigned d, endpoint& e, const trb& cur,
                    const std::vector<td_trb>& td);

  host_dma& dma_;
  options o_;
  std::vector<port> ports_;
  std::vector<slot_state> slots_;
  std::map<std::pair<function*, unsigned>, bool> dev_toggle_;
  std::map<const function*, usb::testing::hub_model*> hubs_;
  std::map<const function*, usb::testing::standard_function*> std_;
  std::uint32_t usbcmd_ = 0, usbsts_ = 0, config_ = 0, crcr_lo_ = 0;
  std::uint64_t dcbaap_ = 0, cmd_ptr_ = 0;
  bool cmd_ccs_ = true, crr_ = false;
  std::uint32_t iman_ = 0, imod_ = 0, erstsz_ = 0;
  std::uint64_t erstba_ = 0, erdp_ = 0, seg_base_ = 0;
  std::uint32_t seg_size_ = 0, ev_enq_ = 0;
  bool ev_pcs_ = true;
  unsigned cnr_left_ = 0;
  bool bios_owned_ = false, os_owned_ = false;
  std::uint32_t legctl_ = ext::legctl_smi_enables;
};

} // namespace vtr::xhci::testing

#include <vtr/xhci/testing/detail/sim_xhci_impl.hpp> // IWYU pragma: export
