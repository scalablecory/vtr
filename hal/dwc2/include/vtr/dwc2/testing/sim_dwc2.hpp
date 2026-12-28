// A register model of the DWC2 host controller in buffer DMA mode, for the driver's tests and a
// program's own. Not for images. It has the registers the driver uses as a regs::sim_space (an
// undeclared offset, a wrong width, a read of a write-only or a write of a read-only register is a
// recorded fault), with the side effects of the core's host-mode programming model:
//  - GRSTCTL: a core soft reset (CSFTRST) and the FIFO flushes clear themselves (at once,
//    or never with `reset_sticks`); AHBIDLE reads set;
//  - GINTSTS: CURMODE reads host once GUSBCFG forces it (never with `mode_sticks`);
//    HCHINT and PRTINT follow HAINT and HPRT0's change bits; the other bits clear when
//    written 1. The interrupt line is (GINTSTS & GINTMSK) with GAHBCFG.GLBL_INTR_EN;
//  - HPRT0: CONNSTS while a function is attached; releasing RST resets the function's bus
//    state and sets ENA and ENACHG; CONNDET, ENA, ENACHG and OVRCURRCHG clear when written
//    1 (a 1 written to ENA disables the port, which the driver may do only as it takes the
//    power: recorded). Without PWR CONNSTS is not set, and with it again, who is attached is
//    seen anew; ENA outlives the power, as in QEMU;
//  - each host channel: setting HCCHAR.CHENA starts what HCCHAR, HCTSIZ and HCDMA
//    describe; step() moves one packet on each enabled channel to or from the attached
//    usb::testing::function, counting HCTSIZ's PKTCNT and XFERSIZE down and HCDMA up, and
//    halts the channel (CHHLTD with XFERCOMPL, STALL, NAK on an interrupt endpoint,
//    XACTERR or BBLERR) as the core does. NAKs on bulk and control endpoints are retried.
//    Writing CHDIS with CHENA halts the channel at the next step;
//  - GAHBCFG bit 4 as the BCM2835 has it (BCM2835 ARM Peripherals 15.2): without it an IN's
//    bytes are not in memory yet when its channel halts;
//  - each step() is a (micro)frame: HFNUM counts and GINTSTS.SOF is raised. A channel with
//    HCSPLT.SPLTENA does one start or complete split with the TT of the hub that HCSPLT names
//    (sim_tt.hpp) and halts: ACK, NYET, NAK, or how the packet ended. An interrupt endpoint's
//    waits for a microframe of ODDFRM's parity. A full- or low-speed device behind a
//    high-speed hub that is spoken to without a split is a violation.
// The model keeps every endpoint's data toggle as a device does (DATA0 after a reset, its hub
// port's too, after configuration and after CLEAR_FEATURE(ENDPOINT_HALT), flipped by each packet it
// accepts) and records a packet whose PID is not the one expected: the toggle the driver tracks is
// checked by every transfer. A packet to a low-speed device without HCCHAR.LSPDDEV (or the reverse)
// is a recorded violation and a transaction error. Faults: `disable_port` (the port disabled with
// the device attached), `frozen` channels (never move, halt or see CHDIS), and the switches below.
//
// DMA addresses are host pointers; every access the model makes is checked against the
// driver's mappings (host_dma), and a violation is recorded. Written from the core's
// host-mode programming model as QEMU's hcd-dwc2.c and the BCM2835's USB documentation
// describe it: it encodes the same reading of the core as the driver, so the driver's
// independent check is QEMU's raspi3b (kernel_usb_raspi3b_qemu), and none has run on a Pi.
#pragma once

#include <cstring>
#include <map>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/testing/sim_tt.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::dwc2::testing {

// A machine::dma_domain over host memory that keeps the books an IOMMU would, and gives
// the device 32-bit bus addresses (the DWC2's HCDMA is 32 bits; host pointers are not):
// each mapping gets its own range of a 32-bit space, with the pointer's offset within its
// 4 KiB page kept so alignment carries over. The model turns a bus address back into the
// host bytes only through a live mapping of the right direction.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;
  // A lease that is mapped now.
  struct entry {
    std::byte* host;
    std::size_t size;
    direction dir;
    std::vector<std::byte> copy; // with `bounce`: what the device sees
  };
  // The device sees only a copy, made at map and written back at unmap, as on a domain that
  // is not coherent: bytes a from_device mapping covers and the device does not write are lost.
  bool bounce = false;
  long live = 0, refused = 0, mismatched = 0;
  long capacity = -1;                  // mappings available (-1: unlimited)
  std::map<std::uint32_t, entry> held; // by bus address
  std::uint32_t next = 0x1000'0000;

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction dir) noexcept;
  void unmap(const lease& buffer, direction dir) noexcept;
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte>) noexcept;
  void unmap_static(std::span<const std::byte>) noexcept {}
  // The host bytes that the `size` bytes at `bus` are, if one mapping of this direction covers
  // them.
  std::byte* resolve(std::uint32_t bus, std::size_t size, direction dir) noexcept;
};
static_assert(machine::dma_domain<host_dma>);

// How the simulated core is built, and the faults of its start.
struct sim_options {
  std::uint32_t snpsid = 0x4f54294a;
  bool external_dma = false; // GHWCFG2 says no internal DMA
  bool reset_sticks = false;
  bool mode_sticks = false;
  bool bcm2835_bus = true; // GAHBCFG bit 4 is the BCM2835's wait for its writes to memory
};

// The simulated controller (above): the driver gets its bus(), and the test plugs functions in.
class sim_dwc2 {
public:
  using space = regs::sim_space<24 + 6 * 8>;
  static constexpr unsigned channels = 8;
  using options = sim_options;

  explicit sim_dwc2(host_dma& dma, options chosen = {}) : dma_(&dma), o_(chosen) { declare(); }
  sim_dwc2(const sim_dwc2&) = delete;
  sim_dwc2& operator=(const sim_dwc2&) = delete;

  space s;
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_; // a dma_wmb before each channel enable (tests only)
#endif
  // --- faults ------------------------------------------------------------------------------
  unsigned xacterr_next = 0;      // the next N packets fail with a transaction error
  bool never_halt = false;        // CHDIS is ignored (the channel keeps running)
  unsigned finish_on_disable = 0; // packets a channel still moves after CHDIS
  bool ignore_wlength = false;    // a device answers past wLength
  std::uint32_t frozen = 0;       // channels (bits) that neither move, nor halt, nor see CHDIS
  std::uint8_t busy_control = 0;  // the device at this address NAKs on endpoint 0
  unsigned miss_acks = 0; // the next N bulk or interrupt IN packets are sent again, with their PID:
                          // the device did not hear that they were taken
  bool keeps_toggles = false; // no reset, configuration or CLEAR_FEATURE behind a hub sets a
                              // device's data toggles back
  std::uint64_t packets = 0, naks = 0, toggle_mismatches = 0, halts_by_disable = 0;
  unsigned max_enabled = 0;
  std::uint64_t repeats = 0; // INs with the other data PID than the driver asked for
  tt_model tt;               // the high-speed hubs' transaction translators
  std::uint32_t microframe = bits::hfnum_mask;

  typename space::bus_type bus() noexcept { return s.bus(); }
  void attach(usb::testing::function* device);
  void detach();
  // The core disables the port with the device still attached (babble or overcurrent on
  // silicon): ENA clears and ENACHG is raised.
  void disable_port() { hprt_ = (hprt_ & ~std::uint64_t{bits::hprt0_ena}) | bits::hprt0_enachg; }
  [[nodiscard]] std::uint64_t port_register() const noexcept { return hprt_; }
  [[nodiscard]] bool irq() const noexcept;
  [[nodiscard]] bool enabled(unsigned channel) const noexcept;

  // One microframe: a packet on each enabled channel. True if anything moved or halted, or the
  // driver waits for the start of a frame.
  bool step();

private:
  using hcchar_r = std::uint32_t;
  static std::uint32_t at(unsigned c, std::uint32_t r) { return dwc2::reg::channel(c, r); }
  struct endpoint_key {
    std::uint8_t address, endpoint;
    bool in;
    auto operator<=>(const endpoint_key&) const = default;
  };
  struct control_state {
    usb::setup_packet setup{};
    usb::testing::bytes response{}, out{};
    std::size_t sent = 0;
    // The function's: an IN's from the SETUP on, an OUT's from the status stage on. While it is
    // nak the core asks again.
    usb::testing::reply answer = usb::testing::reply::nak;
    bool data_done = false; // the data stage is over: the status stage is next
    bool toggle = true;     // the data stage's next PID is DATA1
  };

  std::uint64_t gintsts() const noexcept;
  std::uint32_t haint() const noexcept;

  void declare();

  void soft_reset();

  void write_port(std::uint64_t w);

  void write_hcchar(unsigned c, std::uint64_t w);

  std::optional<tt_route> route_of(unsigned c);
  bool needs_split(unsigned c) { return route_of(c).value_or(tt_route{}).port != 0; }
  bool refuse_whole(unsigned c);
  // The packet that `f` sends from the endpoint, or how it refuses: its toggle follows unless it
  // is to send the packet again (miss_acks).
  usb::testing::reply take_in(usb::testing::function& f, const endpoint_key& from, std::size_t max,
                              usb::testing::bytes& data);
  // The core throws a packet away that came once more: its data PID is the old one.
  bool refuse_repeat(unsigned c, usb::testing::function& f, const endpoint_key& from,
                     std::size_t max);
  // An IN packet the device sends and nobody keeps: how it answered.
  usb::testing::reply lose_in(const tt_model::packet& k, std::size_t max);
  // The TT forgets an interrupt packet, with what the device sent.
  void drop(tt_model::packet& k);
  // step_channel for one packet of a stage, whose end it cannot tell from HCTSIZ.
  void split_packet(unsigned c, const tt_model::packet& k);

  // One start or complete split on channel c.
  bool step_split(unsigned c);

  void start_split(unsigned c, tt_model::packet k, std::uint8_t hub, bool periodic,
                   std::uint32_t tsiz);
  void acknowledge_start(unsigned c);

  void complete_split(unsigned c, const tt_model::packet& k, std::uint8_t hub, bool periodic,
                      std::uint32_t tsiz);

  void halt(unsigned c, std::uint32_t why);

  // The device NAKs: the core asks again by itself.
  bool refuse_control(unsigned c);

  // A data or status stage that the device did not acknowledge. A TT answers STALL for a
  // device that it could not hear (11.17.1).
  bool refuse_stage(unsigned c, usb::testing::reply answer);

  // The device at `addr` did `request`: what that changes outside the function.
  void apply_request(std::uint8_t addr, const usb::setup_packet& request);

  // What a device sent goes to memory. On the BCM2835's bus without the wait, it is still
  // under way when the channel halts: the driver, and so the test, never sees it.
  void store(std::byte* to, const std::byte* from, std::size_t n);

  // One packet of channel c's stage.
  bool step_channel(unsigned c);

  host_dma* dma_;
  options o_;
  usb::testing::function* f_ = nullptr;
  std::map<endpoint_key, bool> toggles_;
  std::map<endpoint_key, usb::testing::bytes> again_; // what a device sends once more
  std::map<std::uint8_t, control_state> control_;
  std::uint64_t hprt_ = bits::hprt0_pwr;
  std::uint64_t hcchar_[channels]{};
  std::uint32_t* capture_ = nullptr; // where halt() says why, for a packet the TT runs
};

} // namespace vtr::dwc2::testing

#include <vtr/dwc2/testing/detail/sim_dwc2_impl.hpp> // IWYU pragma: export
