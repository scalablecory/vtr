// The Synopsys DesignWare USB 2.0 OTG controller (DWC2, "DWC OTG") as a USB host, in
// buffer DMA mode: the BCM2835/6/7's USB controller (the Raspberry Pi 1 to 3, Zero and
// Zero 2 W), modelled by QEMU's raspi machines. A usb::host_controller and usb::root_hub
// (vtr/usb/host.hpp, decision 0070) over a register bus and a DMA domain.
//
// Channels: each running transfer holds one host channel; a control transfer runs its
// SETUP, data and status stages on it in turn. A stage programs HCCHAR (device address,
// endpoint, direction, type, packet size), HCTSIZ (bytes, packets, PID) and HCDMA, and
// enables the channel; the channel halts (HCINT.CHHLTD, the only interrupt unmasked)
// when the stage is done or failed, and HCINT says how. In DMA mode the core retries a
// NAK on bulk and control endpoints itself; an interrupt endpoint's NAK halts the channel
// and ends the transfer with timed_out (host.hpp).
//
// Data toggles: the pipe's toggle is the PID of a bulk or interrupt stage's first packet
// and advances by the packets the channel moved (HCTSIZ.PKTCNT counts down), so it is
// right after short and failed stages too. Control data and status stages are DATA1.
//
// Buffers: DMA addresses must be 4-byte aligned, and what the core writes over a
// non-coherent domain must own its cache lines (vtr/machine/dma_lines.hpp). A stage whose
// buffer does not comply (a frame after an odd headroom, a read into the middle of a line)
// goes through the channel's bounce buffer (copied out after an IN). A bulk or interrupt IN
// then asks for at most bounce_bytes; an OUT or a control data stage that does not fit fails
// with invalid_argument. Every buffer the
// device reads or writes is mapped with the domain for the stage and unmapped when the
// channel halted, so a non-coherent domain's cache maintenance brackets the DMA. The
// SETUP packet and the zero-length status stage use the channel's own small buffer the
// same way.
//
// Cancellation halts the channel (HCCHAR.CHDIS with CHENA); the transfer completes with
// canceled at the halt, when the core no longer touches its buffer. Port loss (the device
// detached, or the port disabled while connected: babble, overcurrent) halts every running
// channel and fails its transfer with not_connected. With the port gone no transaction
// can move data, so a channel that does not report the halt within `halt_polls` reads of
// HCINT is given up (counted in halt_timeouts) rather than waited for: Linux's dwc2 cleans
// channels up on a disconnect without waiting for their halt either.
//
// Control IN data stages are programmed as whole packets (the device may send one full
// packet); a device that answers past wLength inside that packet is cut to wLength (the
// bytes past it are counted in control_overruns, not delivered). Bulk and interrupt INs
// ask for at most HCTSIZ.PKTCNT's 1023 packets, whatever the lease's room.
//
// Interrupts: the core's one line (GINTSTS.HCHINT, PRTINT) only wakes the core; poll()
// does the work. A composition binds the line and calls poll() before it waits for the line
// again (decision 0237).
//
// Bounded waits: the core soft reset, the AHB idle wait, the FIFO flushes and the mode
// switch poll their registers at most `reset_polls` times; a channel halted after a port
// loss, and every channel at shutdown(), at most `halt_polls` times. A channel being
// halted for a cancellation while the port is up is waited for without a bound (the
// device may still be writing its buffer: see README "Known hazards").
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): a stage's buffer (the SETUP packet, an
// OUT's data, a bounce copy) is stored, and what was read of it before is read, before
// the channel is enabled (a dma_rmb and a dma_wmb), and
// HCINT is read before the buffer the device wrote after a dma_rmb. A non-coherent
// domain's map and unmap order more than this; a coherent one does nothing.
//
// A full- or low-speed device behind a high-speed hub needs split transactions, which are
// host<splits<Bus>, Dma>'s (splits.hpp); a host<Bus, Dma> has none of them.
//
// The member functions' bodies are in detail/dwc2_impl.hpp, included at the end.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/dwc2/detail/doubt.hpp>
#include <vtr/io/error.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/usb/controller.hpp>
#include <vtr/usb/host.hpp>

namespace vtr::dwc2 {

inline constexpr unsigned max_channels = 16;
inline constexpr std::uint32_t reset_polls = 1'000'000;
// HCINT reads a channel halted after a port loss, or at shutdown, is given to report it.
inline constexpr std::uint32_t halt_polls = 100'000;
// Per channel: the SETUP packet and status stage buffer, and the bounce buffer.
inline constexpr std::uint32_t small_bytes = 64;
inline constexpr std::uint32_t bounce_bytes = 2048;
inline constexpr std::uint32_t max_transfer = (1u << 19) - 1; // HCTSIZ.XFERSIZE
inline constexpr std::uint32_t max_packets = (1u << 10) - 1;  // HCTSIZ.PKTCNT

namespace reg {
using regs::access;
struct gotgctl : regs::reg<0x000, std::uint32_t, access::rw> {};
struct gahbcfg : regs::reg<0x008, std::uint32_t, access::rw> {};
struct gusbcfg : regs::reg<0x00c, std::uint32_t, access::rw> {};
struct grstctl : regs::reg<0x010, std::uint32_t, access::rw> {};
struct gintsts : regs::reg<0x014, std::uint32_t, access::rw> {}; // mixed: w1c and read-only bits
struct gintmsk : regs::reg<0x018, std::uint32_t, access::rw> {};
struct grxfsiz : regs::reg<0x024, std::uint32_t, access::rw> {};
struct gnptxfsiz : regs::reg<0x028, std::uint32_t, access::rw> {};
struct gsnpsid : regs::reg<0x040, std::uint32_t, access::ro> {};
struct ghwcfg2 : regs::reg<0x048, std::uint32_t, access::ro> {};
struct ghwcfg3 : regs::reg<0x04c, std::uint32_t, access::ro> {};
struct hptxfsiz : regs::reg<0x100, std::uint32_t, access::rw> {};
struct hcfg : regs::reg<0x400, std::uint32_t, access::rw> {};
struct hfnum : regs::reg<0x408, std::uint32_t, access::ro> {};
struct haint : regs::reg<0x414, std::uint32_t, access::ro> {};
struct haintmsk : regs::reg<0x418, std::uint32_t, access::rw> {};
struct hprt0 : regs::reg<0x440, std::uint32_t, access::rw> {}; // mixed: w1c change bits
struct pcgctl : regs::reg<0xe00, std::uint32_t, access::rw> {};
// Host channel n's registers are at 0x500 + 0x20 n.
inline constexpr std::uint32_t channel_base = 0x500, channel_stride = 0x20;
inline constexpr std::uint32_t hcchar = 0x00, hcsplt = 0x04, hcint = 0x08, hcintmsk = 0x0c,
                               hctsiz = 0x10, hcdma = 0x14;
constexpr std::uint32_t channel(unsigned n, std::uint32_t r) noexcept {
  return channel_base + channel_stride * n + r;
}
} // namespace reg

namespace bits {
inline constexpr std::uint32_t snpsid_mask = 0xfffff000, snpsid_otg2 = 0x4f542000,
                               snpsid_otg3 = 0x4f543000;
inline constexpr std::uint32_t ghwcfg2_arch_shift = 3, ghwcfg2_arch_mask = 3,
                               ghwcfg2_arch_internal_dma = 2, ghwcfg2_channels_shift = 14,
                               ghwcfg2_channels_mask = 0xf;
inline constexpr std::uint32_t ghwcfg3_fifo_depth_shift = 16;
inline constexpr std::uint32_t gahbcfg_glbl_intr_en = 1u << 0, gahbcfg_dma_en = 1u << 5;
// GAHBCFG bits 4:1, which belong to the chip the core is in: Synopsys's HBstLen (the AHB
// burst), and on the BCM2835 to BCM2837 something else (BCM2835 ARM Peripherals 15.2,
// USB_GAHBCFG): bit 4, "Wait for all outstanding AXI writes to complete before signalling
// (internally) that DMA is done", and in bits 2:1 the largest burst, 0 being 4.
inline constexpr std::uint32_t gahbcfg_hbstlen_incr4 = 3u << 1, gahbcfg_bcm2835_wait = 1u << 4;
inline constexpr std::uint32_t gusbcfg_force_host = 1u << 29, gusbcfg_force_device = 1u << 30;
inline constexpr std::uint32_t grstctl_csftrst = 1u << 0, grstctl_rxfflsh = 1u << 4,
                               grstctl_txfflsh = 1u << 5, grstctl_txfnum_all = 0x10u << 6,
                               grstctl_ahbidle = 1u << 31;
inline constexpr std::uint32_t gintsts_curmode_host = 1u << 0, gintsts_sof = 1u << 3,
                               gintsts_prtint = 1u << 24, gintsts_hchint = 1u << 25;
inline constexpr std::uint32_t hfnum_mask = 0x3fff; // the (micro)frame's number
inline constexpr std::uint32_t hprt0_connsts = 1u << 0, hprt0_conndet = 1u << 1,
                               hprt0_ena = 1u << 2, hprt0_enachg = 1u << 3,
                               hprt0_ovrcurract = 1u << 4, hprt0_ovrcurrchg = 1u << 5,
                               hprt0_rst = 1u << 8, hprt0_pwr = 1u << 12, hprt0_spd_shift = 17,
                               hprt0_spd_mask = 3;
// Writing 1 to these clears them (ENA: disables the port), so a read-modify-write of
// HPRT0 writes them as 0.
inline constexpr std::uint32_t hprt0_w1c =
    hprt0_conndet | hprt0_ena | hprt0_enachg | hprt0_ovrcurrchg;
inline constexpr std::uint32_t hcchar_epnum_shift = 11, hcchar_epdir_in = 1u << 15,
                               hcchar_lspddev = 1u << 17, hcchar_eptype_shift = 18,
                               hcchar_mc_one = 1u << 20, hcchar_mc_three = 3u << 20,
                               hcchar_devaddr_shift = 22, hcchar_oddfrm = 1u << 29,
                               hcchar_chdis = 1u << 30, hcchar_chena = 1u << 31;
inline constexpr std::uint32_t hcint_xfercompl = 1u << 0, hcint_chhltd = 1u << 1,
                               hcint_ahberr = 1u << 2, hcint_stall = 1u << 3, hcint_nak = 1u << 4,
                               hcint_ack = 1u << 5, hcint_nyet = 1u << 6, hcint_xacterr = 1u << 7,
                               hcint_bblerr = 1u << 8, hcint_frmovrun = 1u << 9,
                               hcint_datatglerr = 1u << 10, hcint_all = 0x7ff;
inline constexpr std::uint32_t hctsiz_xfersize_mask = 0x7ffff, hctsiz_pktcnt_shift = 19,
                               hctsiz_pktcnt_mask = 0x3ff, hctsiz_pid_shift = 29;
inline constexpr std::uint32_t pid_data0 = 0, pid_data1 = 2, pid_setup = 3;
// HCSPLT: the port (from 1) in bits 6:0, the hub's address above it.
inline constexpr std::uint32_t hcsplt_hubaddr_shift = 7, hcsplt_xactpos_all = 3u << 14,
                               hcsplt_compsplt = 1u << 16, hcsplt_spltena = 1u << 31;
} // namespace bits

// What a host without split transactions keeps for them.
struct no_splits {};
// What a host<B> keeps for split transactions: no_splits, or
template <class B>
struct split_table_of {
  using type = no_splits;
};
// the `split_table` of a bus that has one (splits.hpp).
template <class B>
  requires requires { typename B::split_table; }
struct split_table_of<B> {
  using type = typename B::split_table;
};

enum class init_error : std::uint8_t {
  no_device,     // GSNPSID is not a DWC2 core's
  unsupported,   // the core was built without internal DMA
  reset_timeout, // the soft reset, the AHB idle wait or a FIFO flush never finished
  mode_timeout,  // the core did not switch to host mode
  no_memory,     // the domain could not map the channel buffers
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::no_device:
    return "no USB controller of this kind is at this address, or it has no power";
  case init_error::unsupported:
    return "the USB controller cannot fetch data from memory by itself";
  case init_error::reset_timeout:
    return "the USB controller does not come out of its reset";
  case init_error::mode_timeout:
    return "the USB controller does not become the host: is it wired as a device?";
  case init_error::no_memory:
    return "the USB controller cannot reach the driver's memory";
  }
  return "unknown error";
}
// For an object that throws them (raspberry-pi's usb_port).
constexpr vtr::errc to_errc(init_error why) noexcept {
  switch (why) {
  case init_error::no_device:
    return vtr::errc::not_connected;
  case init_error::reset_timeout:
  case init_error::mode_timeout:
    return vtr::errc::timed_out;
  case init_error::unsupported:
  case init_error::no_memory:
    return vtr::errc::unsupported;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain init_error_domain{
    "dwc2 start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

struct host_stats {
  std::uint64_t transfers = 0, stages = 0;
  std::uint64_t stalls = 0, naks = 0, babble = 0, transaction_errors = 0, ahb_errors = 0,
                toggle_errors = 0, frame_overruns = 0;
  std::uint64_t bounced = 0;          // stages through a bounce buffer
  std::uint64_t dma_map_failures = 0; // transfers refused: the domain could not map
  std::uint64_t cancels = 0;          // channels halted for a cancellation
  std::uint64_t port_changes = 0, port_losses = 0;
  std::uint64_t stray_halts = 0;      // CHHLTD on a channel with no transfer
  std::uint64_t halt_timeouts = 0;    // channels given up: no CHHLTD within halt_polls
  std::uint64_t control_overruns = 0; // control INs that answered past wLength (cut)
};

template <regs::bus B, machine::dma_domain Dma>
class host {
public:
  // Whether full- and low-speed devices behind a high-speed hub can be reached: with
  // host<splits<B>, Dma> (splits.hpp). What usb::hub_device asks (hub.hpp).
  static constexpr bool translates_transactions = requires { typename B::split_table; };

  host() noexcept = default;
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  ~host() { shutdown(); }

  // Resets the core and brings it up as a host: core soft reset, host mode forced, FIFOs
  // sized and flushed, buffer DMA, channel-halt and port interrupts, the port powered.
  // `bus`: the core's registers (the tree's reg; 0x1000 bytes are used). `burst`: GAHBCFG
  // bits 4:1 for the chip. The default is for the BCM2835 to BCM2837, where an IN could
  // otherwise complete before its last bytes are in memory; another chip has its own
  // (often gahbcfg_hbstlen_incr4).
  std::expected<void, init_error> init(B bus, Dma& dma,
                                       std::uint32_t burst = bits::gahbcfg_bcm2835_wait) noexcept;

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] unsigned channels() const noexcept { return channels_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] unsigned running() const noexcept;
  // The split transactions' counts (split_stats, splits.hpp).
  [[nodiscard]] const auto& split_counts() const noexcept
    requires translates_transactions
  {
    return split_.stats;
  }

  // --- root_hub ----------------------------------------------------------------------------
  usb::port_status port() noexcept;
  void set_port_reset(bool on) noexcept;

  // --- host_controller ---------------------------------------------------------------------
  void submit(usb::transfer& t) noexcept {
    ++stats_.transfers;
    q_.submit(t);
  }

  bool poll() noexcept;

  // Halts every channel (waiting for each at most halt_polls reads: see the header), fails
  // every transfer with closed, powers the port off and disables the core's interrupts and
  // DMA.
  void shutdown() noexcept;

private:
  // A channel's own DMA memory: the SETUP packet and zero-length stages, and the bounce
  // buffer, each cache-line aligned so a non-coherent domain's maintenance touches
  // nothing else.
  struct alignas(64) channel_buffers {
    std::byte small[small_bytes];
    std::byte bounce[bounce_bytes];
  };
  enum class stage_kind : std::uint8_t { setup, data, status, transfer };
  struct chan {
    usb::transfer* t = nullptr;
    stage_kind stage = stage_kind::transfer;
    bool halting = false; // CHDIS written: the next halt ends the transfer as canceled
    bool lost = false;    // halted because the port went away: not_connected
    bool in = false;      // this stage's direction
    bool bounced = false; // this stage's buffer is the bounce buffer
    bool mapped_lease = false, mapped_small = false;
    std::uint32_t bytes = 0;   // XFERSIZE programmed
    std::uint32_t packets = 0; // PKTCNT programmed
    std::uint32_t moved = 0;   // the data stage's bytes (control), or the transfer's
    lease buf{};               // what is mapped for this stage (the transfer's, or own)
  };

  std::uint32_t read_ch(unsigned c, std::uint32_t r) noexcept {
    return r_.bus().template read<std::uint32_t>(reg::channel(c, r));
  }
  void write_ch(unsigned c, std::uint32_t r, std::uint32_t v) noexcept {
    r_.bus().template write<std::uint32_t>(reg::channel(c, r), v);
  }
  void write_port(std::uint32_t v) noexcept { r_.template write<reg::hprt0>(v & ~bits::hprt0_w1c); }
  bool wait_set(std::uint32_t bit) noexcept;
  bool wait_clear(std::uint32_t bit) noexcept;

  // Port interrupt: the change bits cleared (written back as 1), and every running
  // transfer failed if the port is no longer usable (detached, or disabled while still
  // connected). A channel that reports its halt is finished by service_channel as usual;
  // one that does not within halt_polls is finished here (no transaction runs on a port
  // that is gone).
  bool service_port() noexcept;
  // A channel given up by service_port stays out of use until HCCHAR.CHENA reads clear.
  bool wedged(unsigned c) noexcept;
  // Whether channel c reports CHHLTD within halt_polls reads (left set for service_channel).
  bool wait_halted(unsigned c) noexcept;

  // Asks channel c to halt. A channel that halted on its own already (CHENA clear, its
  // CHHLTD not yet serviced) is left alone: CHENA written again would start it.
  void halt(unsigned c) noexcept;

  // Starts transfer `t` on free channel `c`, or finishes it at once if it cannot run.
  void start(unsigned c, usb::transfer& t) noexcept;

  void begin_setup(unsigned c) noexcept;
  // The control status stage: zero bytes, DATA1, opposite to the data stage (IN when there
  // was none).
  void begin_status(unsigned c) noexcept;
  void program_small(unsigned c, bool in, std::uint32_t bytes, std::uint32_t pid) noexcept;

  // A data stage (control) or a bulk or interrupt transfer: `bytes` from or into the
  // transfer's lease (IN: into its spare room).
  void begin_data(unsigned c, bool in, std::uint32_t bytes, bool toggle) noexcept;

  void program(unsigned c, bool in, std::uint32_t bytes, std::uint32_t packets, std::uint32_t pid,
               dma_addr a) noexcept;
  // HCCHAR for channel c's stage, without ODDFRM and CHENA.
  std::uint32_t characteristics(unsigned c) noexcept;

  // The stage's buffers unmapped (after the channel halted); an IN through the bounce
  // buffer copied into the lease. Returns the bytes the stage moved.
  std::uint32_t end_stage(unsigned c) noexcept;
  // Packets the channel moved in this stage (PKTCNT counts down).
  std::uint32_t packets_moved(unsigned c) noexcept;

  bool service_channel(unsigned c) noexcept;
  void begin_data_stage(unsigned c) noexcept;
  // After a halt for a cancellation or a lost port: the channel's size and address are
  // pointed at its own buffer with nothing to move, so a core (or model) that still
  // services the old request moves nothing into memory that is no longer the device's.
  void park(unsigned c) noexcept {
    write_ch(c, reg::hctsiz, 0);
    write_ch(c, reg::hcdma, 0);
  }

  void finish(unsigned c, io::result<std::size_t> r) noexcept;

  // --- split transactions (splits.hpp; the bodies are in detail/splits_impl.hpp) -----------
  std::uint16_t microframe() noexcept;
  // Looks up the route of channel c's transfer; false if it cannot be done in splits.
  bool split_admit(unsigned c) noexcept
    requires translates_transactions;
  // A stage of ch_[c].bytes at `address` starts, its first packet with `pid`.
  void split_begin(unsigned c, std::uint32_t pid, std::uint32_t address) noexcept
    requires translates_transactions;
  // The packet's next transaction: now, or when its microframe comes.
  void split_send(unsigned c) noexcept
    requires translates_transactions;
  void split_wait(unsigned c, std::uint32_t due) noexcept
    requires translates_transactions;
  void split_again(unsigned c, std::uint32_t due) noexcept
    requires translates_transactions;
  // The start-of-frame interrupt: the channels whose microframe has come go on.
  bool split_sof() noexcept
    requires translates_transactions;
  void split_watch_frames() noexcept
    requires translates_transactions;
  // When the TT is done with channel c's interrupt packet, started in microframe `at`: ns of its
  // frame, or 0 if that is too late for its complete splits.
  std::uint32_t split_fits(unsigned c, std::uint32_t at) noexcept
    requires translates_transactions;
  // The hub may keep channel c's packet, which is given up: it is to drop it.
  void split_lose(unsigned c) noexcept
    requires translates_transactions;
  // Starts the next Clear_TT_Buffer on free channel c; false if there is none to start.
  bool split_clear(unsigned c) noexcept
    requires translates_transactions;
  void split_cleared(bool taken) noexcept
    requires translates_transactions;
  // Whether `t` may run beside the Clear_TT_Buffers that are due.
  bool split_may_run(const usb::transfer& t) const noexcept
    requires translates_transactions;
  // A transaction ended with `hcint`: nothing while the stage goes on, or how it ended.
  std::optional<std::uint32_t> split_ended(unsigned c, std::uint32_t hcint) noexcept
    requires translates_transactions;
  bool split_cancel(unsigned c) noexcept
    requires translates_transactions;
  // Ends the transfer of a channel that is not enabled, with what moved before.
  void split_drop(unsigned c, io::error why) noexcept
    requires translates_transactions;
  // What a control transfer that succeeded says about where devices are.
  void split_learn(const usb::transfer& t) noexcept
    requires translates_transactions;
  void split_forget() noexcept
    requires translates_transactions;
  // Channel c does its stage in splits.
  [[nodiscard]] bool splitting(unsigned c) const noexcept {
    if constexpr (translates_transactions)
      return split_.channels[c].active;
    else
      return false;
  }
  // Channel c has a transfer and is not enabled: no halt will come.
  [[nodiscard]] bool paused(unsigned c) const noexcept {
    if constexpr (translates_transactions)
      return split_.channels[c].waiting;
    else
      return false;
  }

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  unsigned channels_ = 0;
  std::uint32_t wedged_ = 0; // channels given up without a halt (service_port)
  std::array<chan, max_channels> ch_{};
  std::array<channel_buffers, max_channels> bufs_{};
  usb::transfer_queue q_;
  host_stats stats_{};
  bool ready_ = false;
  [[no_unique_address]] typename split_table_of<B>::type split_{};
};

} // namespace vtr::dwc2

#include <vtr/dwc2/detail/dwc2_impl.hpp> // IWYU pragma: export
