// A register model of the Cadence GEM, for the driver's tests and a program's own. Not for images.
// Written from UG1085 (chapter 34 and the GEM register reference) with QEMU's behaviour where the
// TRM leaves room (hw/net/cadence_gem.c), so a driver that passes here also runs on QEMU
// xlnx-zcu102:
//  - the registers the driver uses as a regs::sim_space (an undeclared offset, a wrong
//    width, a read of a write-only or a write of a read-only register is a fault);
//  - no reset bit; the module ID, design configurations 1 and 6 (64-bit DMA, priority
//    queues) as options; specific address 1 loaded with the "board" MAC and inactive until
//    its high word is written (as QEMU);
//  - receive: a frame is accepted by the address filter (broadcast, the 64-bit multicast
//    and unicast hash, specific address 1), written into the buffer of the descriptor at
//    the queue pointer (across descriptors when longer than the DMA buffer size, start of
//    frame on the first, end of frame and the length on the last) and written back used.
//    The device then reads the next descriptor and keeps it: if it was not the device's,
//    receive stops (RX status "buffer not available", the used-bit-read interrupt) until
//    network control is written with receive enabled, as QEMU does;
//  - transmit: network control's start bit sends every descriptor from the queue pointer
//    whose used bit is clear (gathering to the last-buffer bit), sets used in the first
//    descriptor of each frame (transmit complete), and stops at a used one (the
//    used-bit-read interrupt). As options: starts that are lost (written while the
//    transmitter is busy on silicon), a transmitter that needs time to stop and loses them
//    meanwhile (stop_late), a paused one (go set), and a frame that fails (the error in the
//    transmit status, the queue pointer back at the base);
//  - priority queue 1 (ZynqMP has one): its pointers are read when receive and transmit
//    run; a queue whose descriptor is not a parked one the driver mapped is a violation
//    (QEMU would read whatever is at address 0);
//  - interrupts: the status register is read-to-clear (or, with design configuration 1
//    bit 23 clear, clear-on-write), enable and disable set the mask, causes are latched
//    only when unmasked (as QEMU), and the line is the status being non-zero;
//  - the MDIO port: the PHY maintenance register runs clause 22 frames (start 01) and
//    clause 45 address/read/write frames (start 00) on a phy::testing::sim_mdio bus with a
//    QEMU-like PHY at address 23; network status's idle bit (stuck busy, or busy for some
//    reads after each frame with the data arriving at the end, as options).
// Device addresses are host pointers (host_dma). Every DMA the model makes is checked
// against the mappings the driver holds; a broken rule is recorded in `violations`. The
// device runs inside the calls the test makes, and inside host_dma::map when the test
// sets its on_map hook (a device running concurrently with the driver).
#pragma once

#include <algorithm>
#include <cstring>
#include <deque>
#include <optional>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/cadence/gem.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::cadence::testing {

using machine::testing::host_dma;

// How the simulated GEM is built, and the faults it has.
struct sim_gem_options {
  io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
  std::uint32_t modid = 0x40070106; // QEMU's xlnx-zynqmp revision: module ID 7
  // Data bus width default 1 (32 bits); bit 23 set: the interrupt status is read-to-clear
  // (clear: it clears when written back, the status registers are then read-write).
  std::uint32_t dcfg1 = 0x02d00110;
  std::uint32_t queues = 2; // queue 0 and priority queue 1, as ZynqMP
  bool addr64 = true;       // design configuration 6 bit 23
  bool mdio_stuck = false;  // network status never idle
  // Each MDIO frame keeps the port busy for this many network status reads; the data of
  // a read frame reaches the maintenance register only when it ends (silicon's 26 us).
  unsigned mdio_busy_reads = 0;
  bool tx_go_stuck = false; // transmit status's go bit never clears
  bool cable = true;
  bool loopback_local = false; // sent frames are received (as QEMU's PHY loopback)
  bool record_tx = true;
  bool tx_paused = false;        // start is recorded (go set: the transmitter is busy); the ring
                                 // is not processed until run_tx
  unsigned tx_ignore_starts = 0; // the next starts are lost (written while busy, on silicon)
  // The next frame sent fails with these transmit status bits: not sent, its descriptor
  // left as it was, the queue pointer back at the base, the transmitter stopped (UG1085).
  // The status bits' interrupt causes are raised with it.
  std::uint32_t tx_fail_bits = 0;
  bool tx_fail_writes_back = false; // its descriptor comes back all the same, with an error
};

// The simulated GEM (above): the driver gets its bus(), and the test plays the wire.
class sim_gem {
public:
  using space = regs::sim_space<64>; // the base registers and seven priority queues' four
  using options = sim_gem_options;
  static constexpr std::uint8_t phy_address = 23;

  explicit sim_gem(host_dma& dma, options chosen = options());
  sim_gem(const sim_gem&) = delete;
  sim_gem& operator=(const sim_gem&) = delete;

  space::bus_type bus() noexcept { return s.bus(); }
  options& opts() noexcept { return o_; }
  phy::testing::sim_mdio& mdio_bus() noexcept { return mdio_; }

  space s;
  std::deque<std::vector<std::byte>> sent;
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_; // a dma_wmb before each transmit start (tests only)
#endif
  std::uint64_t rx_dropped = 0, rx_stalled = 0; // filtered or disabled; no descriptor
  unsigned irq_raises = 0;                      // the line going high
  unsigned mdio_frames = 0;

  // --- the wire side -------------------------------------------------------------------
  // A frame arrives (without FCS). False if the device did not take it.
  bool deliver(std::span<const std::byte> frame);
  // Writes back the descriptor at the queue pointer as completed with control word `w1`
  // (its own length and frame bits) without touching its buffer: what a device that
  // misbehaves gives the driver. False if the device holds no descriptor there.
  bool forge_rx(std::uint32_t w1);
  // Sets the used bit of receive or transmit descriptor `index` whatever the pointer: a stray
  // write-back.
  void forge_used(bool rx, std::uint32_t index);
  void set_cable(bool in);
  void run_tx();
  // From now on the transmitter needs `lag` to stop after the used descriptor that it told of by
  // an interrupt: go stays set so long, and a start written meanwhile is lost. Nothing tells of
  // the end.
  void stop_late(time::clock_ref clock, time::duration lag) noexcept {
    stop_clock_ = clock;
    stop_lag_ = lag;
  }
  // An interrupt cause the model does not otherwise produce (an overrun, a bus error).
  void raise_cause(std::uint32_t cause) { raise(cause); }

  [[nodiscard]] bool line() const noexcept { return isr_ != 0; }
  [[nodiscard]] std::uint32_t isr() const noexcept { return isr_; }
  [[nodiscard]] std::uint32_t imr() const noexcept { return imr_; }
  [[nodiscard]] bool rx_stopped() const noexcept { return rx_cached_used_; }
  [[nodiscard]] std::uint32_t reg32(std::uint32_t off) const noexcept;
  [[nodiscard]] bool sar_active() const noexcept { return sar_active_; }

private:
  using slot = space::slot;
  static std::uint32_t load32(const std::byte* p);
  static void store32(std::byte* p, std::uint32_t v) { std::memcpy(p, &v, 4); }
  std::uint32_t nwctrl() const noexcept { return reg32(gem_reg::nwctrl::offset); }
  std::uint32_t nwcfg() const noexcept { return reg32(gem_reg::nwcfg::offset); }
  std::uint32_t dmacfg() const noexcept { return reg32(gem_reg::dmacfg::offset); }
  bool addr64() const noexcept { return dmacfg() & gem_bits::dmacfg_addr64; }
  std::uint64_t hi(std::uint32_t off) const noexcept;
  std::uint64_t rx_base() const noexcept { return hi(gem_reg::rbqph::offset) | rxqbase_; }
  std::uint64_t tx_base() const noexcept { return hi(gem_reg::tbqph::offset) | txqbase_; }
  std::byte* desc_at(std::uint64_t a);
  void advance_rx(const std::byte* d);
  // The device reads the descriptor at its pointer and keeps it.
  void read_rx_desc();
  void check_parked(bool rx);
  bool accepts(std::span<const std::byte> f) const noexcept;
  void raise(std::uint32_t cause);
  void reg_or(std::uint32_t off, std::uint32_t v) { s.raise(off, v); }

  void process_tx();
  bool mdio_loop() const noexcept;
  void write_nwctrl(std::uint32_t v);
  void mdio_frame(std::uint32_t v);
  // Network status: the management port idle bit (bit 2) clear while a frame runs.
  std::uint64_t read_nwstatus();
  [[nodiscard]] bool isr_read_clear() const noexcept;

  void reset();

  template <class R>
  void add(space::read_hook r = nullptr, space::write_hook w = nullptr);
  void add_at(std::uint32_t off, regs::access a, space::read_hook r = nullptr,
              space::write_hook w = nullptr);
  static sim_gem& self(void* c) noexcept { return *static_cast<sim_gem*>(c); }

  void declare();

  host_dma* dma_;
  options o_;
  phy::testing::sim_mdio mdio_;
  std::uint32_t isr_ = 0, imr_ = 0x07ffffff;
  std::uint64_t rx_ptr_ = 0, tx_ptr_ = 0;
  std::uint32_t rxqbase_ = 0, txqbase_ = 0, q1_rx_ = 0, q1_tx_ = 0;
  std::uint16_t c45_addr_ = 0;
  unsigned mdio_busy_ = 0;
  std::uint32_t mdio_result_ = 0;
  bool rx_cached_used_ = true;
  bool sar_active_ = false;
  bool tx_started_ = false;                   // a start recorded while paused
  std::optional<time::clock_ref> stop_clock_; // stop_late's, and when the last stop is over
  time::duration stop_lag_{};
  time::instant stopped_at_{};
  [[nodiscard]] bool stopping() const noexcept {
    return stop_clock_ && stop_clock_->now() < stopped_at_;
  }

public:
  unsigned tx_starts_lost = 0; // starts ignored (tx_ignore_starts, stop_late)
};

} // namespace vtr::cadence::testing

#include <vtr/cadence/testing/detail/sim_gem_impl.hpp> // IWYU pragma: export
