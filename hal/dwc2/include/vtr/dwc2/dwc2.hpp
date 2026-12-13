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
// Buffers: DMA addresses must be 4-byte aligned. A stage whose buffer is not (a frame
// after an odd headroom) goes through the channel's bounce buffer (copied out after an
// IN), if it fits; otherwise the transfer fails with invalid_argument. Every buffer the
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
// does the work. A composition binds the line, and re-arms a level-triggered line after
// poll() (platform::rearm_irq).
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
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/io/error.hpp>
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
inline constexpr std::uint32_t gahbcfg_glbl_intr_en = 1u << 0, gahbcfg_hbstlen_incr4 = 3u << 1,
                               gahbcfg_dma_en = 1u << 5;
inline constexpr std::uint32_t gusbcfg_force_host = 1u << 29, gusbcfg_force_device = 1u << 30;
inline constexpr std::uint32_t grstctl_csftrst = 1u << 0, grstctl_rxfflsh = 1u << 4,
                               grstctl_txfflsh = 1u << 5, grstctl_txfnum_all = 0x10u << 6,
                               grstctl_ahbidle = 1u << 31;
inline constexpr std::uint32_t gintsts_curmode_host = 1u << 0, gintsts_prtint = 1u << 24,
                               gintsts_hchint = 1u << 25;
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
                               hcchar_mc_one = 1u << 20, hcchar_devaddr_shift = 22,
                               hcchar_oddfrm = 1u << 29, hcchar_chdis = 1u << 30,
                               hcchar_chena = 1u << 31;
inline constexpr std::uint32_t hcint_xfercompl = 1u << 0, hcint_chhltd = 1u << 1,
                               hcint_ahberr = 1u << 2, hcint_stall = 1u << 3, hcint_nak = 1u << 4,
                               hcint_xacterr = 1u << 7, hcint_bblerr = 1u << 8,
                               hcint_frmovrun = 1u << 9, hcint_datatglerr = 1u << 10,
                               hcint_all = 0x7ff;
inline constexpr std::uint32_t hctsiz_xfersize_mask = 0x7ffff, hctsiz_pktcnt_shift = 19,
                               hctsiz_pktcnt_mask = 0x3ff, hctsiz_pid_shift = 29;
inline constexpr std::uint32_t pid_data0 = 0, pid_data1 = 2, pid_setup = 3;
} // namespace bits

enum class init_error : std::uint8_t {
  no_device,     // GSNPSID is not a DWC2 core's
  unsupported,   // the core was built without internal DMA
  reset_timeout, // the soft reset, the AHB idle wait or a FIFO flush never finished
  mode_timeout,  // the core did not switch to host mode
  no_memory,     // the domain could not map the channel buffers
};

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
  host() noexcept = default;
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  ~host() { shutdown(); }

  // Resets the core and brings it up as a host: core soft reset, host mode forced, FIFOs
  // sized and flushed, buffer DMA, channel-halt and port interrupts, the port powered.
  // `bus`: the core's registers (the tree's reg; 0x1000 bytes are used).
  std::expected<void, init_error> init(B bus, Dma& dma) noexcept {
    shutdown();
    r_ = regs::block<B>(bus);
    dma_ = &dma;
    const std::uint32_t id = r_.template read<reg::gsnpsid>().raw() & bits::snpsid_mask;
    if (id != bits::snpsid_otg2 && id != bits::snpsid_otg3)
      return std::unexpected(init_error::no_device);
    const std::uint32_t hw2 = r_.template read<reg::ghwcfg2>().raw();
    if (((hw2 >> bits::ghwcfg2_arch_shift) & bits::ghwcfg2_arch_mask) !=
        bits::ghwcfg2_arch_internal_dma)
      return std::unexpected(init_error::unsupported);
    channels_ = std::min<unsigned>(
        ((hw2 >> bits::ghwcfg2_channels_shift) & bits::ghwcfg2_channels_mask) + 1, max_channels);

    r_.template write<reg::gahbcfg>(0); // interrupts and DMA off
    if (!wait_set(bits::grstctl_ahbidle))
      return std::unexpected(init_error::reset_timeout);
    r_.template write<reg::grstctl>(bits::grstctl_csftrst);
    if (!wait_clear(bits::grstctl_csftrst) || !wait_set(bits::grstctl_ahbidle))
      return std::unexpected(init_error::reset_timeout);
    r_.template write<reg::pcgctl>(0); // PHY clock running
    r_.template write<reg::gusbcfg>(
        (r_.template read<reg::gusbcfg>().raw() & ~bits::gusbcfg_force_device) |
        bits::gusbcfg_force_host);
    bool host_mode = false;
    for (std::uint32_t i = 0; i < reset_polls && !host_mode; ++i)
      host_mode = (r_.template read<reg::gintsts>().raw() & bits::gintsts_curmode_host) != 0;
    if (!host_mode)
      return std::unexpected(init_error::mode_timeout);
    r_.template write<reg::hcfg>(0); // FS/LS PHY clock select 0: a UTMI+ PHY (the BCM283x's)

    // FIFOs, in 32-bit words, inside the core's FIFO RAM (GHWCFG3.DFIFO_DEPTH).
    constexpr std::uint32_t rx = 512, np = 256, per = 256;
    const std::uint32_t depth =
        r_.template read<reg::ghwcfg3>().raw() >> bits::ghwcfg3_fifo_depth_shift;
    if (depth >= rx + np + per) {
      r_.template write<reg::grxfsiz>(rx);
      r_.template write<reg::gnptxfsiz>((np << 16) | rx);
      r_.template write<reg::hptxfsiz>((per << 16) | (rx + np));
    }
    r_.template write<reg::grstctl>(bits::grstctl_txfflsh | bits::grstctl_txfnum_all);
    if (!wait_clear(bits::grstctl_txfflsh))
      return std::unexpected(init_error::reset_timeout);
    r_.template write<reg::grstctl>(bits::grstctl_rxfflsh);
    if (!wait_clear(bits::grstctl_rxfflsh))
      return std::unexpected(init_error::reset_timeout);

    for (unsigned c = 0; c < channels_; ++c) {
      write_ch(c, reg::hcintmsk, 0);
      write_ch(c, reg::hcint, bits::hcint_all);
    }
    // The channels' own buffers, mapped once to check the domain reaches them; each stage
    // maps them again (with cache maintenance) while the device uses them.
    for (unsigned c = 0; c < channels_; ++c) {
      lease probe = lease::borrow(std::span<std::byte>(bufs_[c].small));
      const auto a = dma.map(probe, machine::dma_direction::both);
      if (!a || a->value % 4 != 0 || a->value + bounce_bytes + small_bytes > 0xffffffffull) {
        if (a)
          dma.unmap(probe, machine::dma_direction::both);
        return std::unexpected(init_error::no_memory);
      }
      dma.unmap(probe, machine::dma_direction::both);
    }
    r_.template write<reg::haintmsk>(0);
    r_.template write<reg::gintsts>(~bits::gintsts_curmode_host); // clear what is pending
    r_.template write<reg::gintmsk>(bits::gintsts_hchint | bits::gintsts_prtint);
    r_.template write<reg::gahbcfg>(bits::gahbcfg_dma_en | bits::gahbcfg_hbstlen_incr4 |
                                    bits::gahbcfg_glbl_intr_en);
    write_port(bits::hprt0_pwr);
    for (auto& ch : ch_)
      ch = {};
    wedged_ = 0; // the soft reset stopped every channel
    ready_ = true;
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] unsigned channels() const noexcept { return channels_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] unsigned running() const noexcept {
    unsigned n = 0;
    for (unsigned c = 0; c < channels_; ++c)
      n += ch_[c].t != nullptr;
    return n;
  }

  // --- root_hub ----------------------------------------------------------------------------
  usb::port_status port() noexcept {
    if (!ready_)
      return {};
    const std::uint32_t p = r_.template read<reg::hprt0>().raw();
    usb::port_status s;
    s.connected = (p & bits::hprt0_connsts) != 0;
    s.enabled = (p & bits::hprt0_ena) != 0;
    s.overcurrent = (p & bits::hprt0_ovrcurract) != 0;
    switch ((p >> bits::hprt0_spd_shift) & bits::hprt0_spd_mask) {
    case 0:
      s.speed = usb::speed::high;
      break;
    case 2:
      s.speed = usb::speed::low;
      break;
    default:
      s.speed = usb::speed::full;
      break;
    }
    return s;
  }
  void set_port_reset(bool on) noexcept {
    if (!ready_)
      return;
    const std::uint32_t p = r_.template read<reg::hprt0>().raw();
    write_port(on ? (p | bits::hprt0_rst) : (p & ~bits::hprt0_rst));
  }

  // --- host_controller ---------------------------------------------------------------------
  void submit(usb::transfer& t) noexcept {
    ++stats_.transfers;
    q_.submit(t);
  }

  bool poll() noexcept {
    bool progress = false;
    if (!ready_) {
      q_.fail_pending(io::error::closed);
      return q_.deliver();
    }
    const std::uint32_t gint = r_.template read<reg::gintsts>().raw();
    if (gint & bits::gintsts_prtint)
      progress |= service_port();
    if (gint & bits::gintsts_hchint) {
      const std::uint32_t haint = r_.template read<reg::haint>().raw();
      for (unsigned c = 0; c < channels_; ++c)
        if (haint & (1u << c))
          progress |= service_channel(c);
    }
    for (unsigned c = 0; c < channels_; ++c) {
      chan& ch = ch_[c];
      if (ch.t != nullptr && ch.t->cancel_requested && !ch.halting) {
        halt(c);
        progress = true;
      }
    }
    for (unsigned c = 0; c < channels_; ++c) {
      if (ch_[c].t != nullptr || wedged(c))
        continue;
      usb::transfer* t = q_.next();
      if (t == nullptr)
        break;
      progress = true;
      start(c, *t);
    }
    progress |= q_.reap_canceled();
    progress |= q_.deliver();
    return progress;
  }

  // Halts every channel (waiting for each at most halt_polls reads: see the header), fails
  // every transfer with closed, powers the port off and disables the core's interrupts and
  // DMA.
  void shutdown() noexcept {
    if (!ready_)
      return;
    for (unsigned c = 0; c < channels_; ++c) {
      if (ch_[c].t == nullptr)
        continue;
      if (!ch_[c].halting)
        halt(c);
      if (!wait_halted(c))
        ++stats_.halt_timeouts;
      write_ch(c, reg::hcint, bits::hcint_all);
      end_stage(c);
      park(c);
      finish(c, std::unexpected(io::error::closed));
    }
    q_.fail_pending(io::error::closed);
    r_.template write<reg::gahbcfg>(0);
    r_.template write<reg::gintmsk>(0);
    r_.template write<reg::haintmsk>(0);
    write_port(0);
    ready_ = false;
    q_.deliver();
  }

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
  bool wait_set(std::uint32_t bit) noexcept {
    for (std::uint32_t i = 0; i < reset_polls; ++i)
      if (r_.template read<reg::grstctl>().raw() & bit)
        return true;
    return false;
  }
  bool wait_clear(std::uint32_t bit) noexcept {
    for (std::uint32_t i = 0; i < reset_polls; ++i)
      if (!(r_.template read<reg::grstctl>().raw() & bit))
        return true;
    return false;
  }

  // Port interrupt: the change bits cleared (written back as 1), and every running
  // transfer failed if the port is no longer usable (detached, or disabled while still
  // connected). A channel that reports its halt is finished by service_channel as usual;
  // one that does not within halt_polls is finished here (no transaction runs on a port
  // that is gone).
  bool service_port() noexcept {
    const std::uint32_t p = r_.template read<reg::hprt0>().raw();
    const std::uint32_t changes =
        p & (bits::hprt0_conndet | bits::hprt0_enachg | bits::hprt0_ovrcurrchg);
    r_.template write<reg::hprt0>((p & ~bits::hprt0_w1c) | changes);
    ++stats_.port_changes;
    if ((p & bits::hprt0_connsts) && (p & bits::hprt0_ena))
      return true;
    for (unsigned c = 0; c < channels_; ++c) {
      if (ch_[c].t == nullptr)
        continue;
      if (!ch_[c].halting) {
        ch_[c].lost = true;
        halt(c);
      }
      if (wait_halted(c))
        continue;
      ++stats_.halt_timeouts;
      ++(ch_[c].lost ? stats_.port_losses : stats_.cancels);
      const bool lost = ch_[c].lost;
      end_stage(c);
      park(c);
      wedged_ |= 1u << c; // not reused while it still reads enabled
      finish(c, std::unexpected(lost ? io::error::not_connected : io::error::canceled));
    }
    return true;
  }
  // A channel given up by service_port stays out of use until HCCHAR.CHENA reads clear.
  bool wedged(unsigned c) noexcept {
    if (!(wedged_ & (1u << c)))
      return false;
    if (read_ch(c, reg::hcchar) & bits::hcchar_chena)
      return true;
    wedged_ &= ~(1u << c);
    return false;
  }
  // Whether channel c reports CHHLTD within halt_polls reads (left set for service_channel).
  bool wait_halted(unsigned c) noexcept {
    for (std::uint32_t i = 0; i < halt_polls; ++i)
      if (read_ch(c, reg::hcint) & bits::hcint_chhltd)
        return true;
    return false;
  }

  // Asks channel c to halt. A channel that halted on its own already (CHENA clear, its
  // CHHLTD not yet serviced) is left alone: CHENA written again would start it.
  void halt(unsigned c) noexcept {
    ch_[c].halting = true;
    const std::uint32_t v = read_ch(c, reg::hcchar);
    if (v & bits::hcchar_chena)
      write_ch(c, reg::hcchar, v | bits::hcchar_chdis | bits::hcchar_chena);
  }

  // Starts transfer `t` on free channel `c`, or finishes it at once if it cannot run.
  void start(unsigned c, usb::transfer& t) noexcept {
    chan& ch = ch_[c];
    ch = chan{};
    ch.t = &t;
    const usb::pipe& p = *t.p;
    if (!port().enabled) {
      finish(c, std::unexpected(io::error::not_connected));
      return;
    }
    if (p.max_packet == 0 || p.max_packet > 1024 || p.endpoint > 15 || p.address > 127 ||
        p.type == usb::transfer_type::isochronous) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    if (p.type == usb::transfer_type::control) {
      const std::uint32_t room =
          t.setup.in() ? usb::control_in_room(p, t.setup.length) : t.setup.length;
      if (t.setup.in() ? t.buffer.tailroom() < room : t.buffer.size() != t.setup.length) {
        finish(c, std::unexpected(io::error::invalid_argument));
        return;
      }
      begin_setup(c);
      return;
    }
    if (p.dir == usb::direction::in) {
      // Up to the lease's room in whole packets, as far as HCTSIZ can count (XFERSIZE
      // bytes, PKTCNT packets).
      t.requested = usb::in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
      const std::uint32_t cap =
          std::min(max_transfer - max_transfer % p.max_packet, max_packets * p.max_packet);
      if (t.requested > cap)
        t.requested = cap;
      if (t.requested == 0) {
        finish(c, std::unexpected(io::error::invalid_argument));
        return;
      }
    } else {
      t.requested = t.buffer.size();
      if (t.requested > max_transfer) {
        finish(c, std::unexpected(io::error::invalid_argument));
        return;
      }
    }
    ch.stage = stage_kind::transfer;
    begin_data(c, p.dir == usb::direction::in, t.requested, p.toggle);
  }

  void begin_setup(unsigned c) noexcept {
    chan& ch = ch_[c];
    ch.stage = stage_kind::setup;
    ch.t->setup.encode(std::span<std::byte, 8>(bufs_[c].small, 8));
    program_small(c, false, 8, bits::pid_setup);
  }
  // The control status stage: zero bytes, DATA1, opposite to the data stage (IN when there
  // was none).
  void begin_status(unsigned c) noexcept {
    chan& ch = ch_[c];
    ch.stage = stage_kind::status;
    const bool in = ch.t->setup.length == 0 || !ch.t->setup.in();
    program_small(c, in, 0, bits::pid_data1);
  }
  void program_small(unsigned c, bool in, std::uint32_t bytes, std::uint32_t pid) noexcept {
    chan& ch = ch_[c];
    ch.buf = lease::borrow(std::span<std::byte>(bufs_[c].small));
    const auto dir = in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
    const auto a = dma_->map(ch.buf, dir);
    if (!a) {
      ++stats_.dma_map_failures;
      ch.buf.reset();
      finish(c, std::unexpected(io::error::no_buffer_space));
      return;
    }
    ch.mapped_small = true;
    ch.in = in;
    ch.bounced = false;
    program(c, in, bytes, 1, pid, *a);
  }

  // A data stage (control) or a bulk or interrupt transfer: `bytes` from or into the
  // transfer's lease (IN: into its spare room).
  void begin_data(unsigned c, bool in, std::uint32_t bytes, bool toggle) noexcept {
    chan& ch = ch_[c];
    usb::transfer& t = *ch.t;
    ch.in = in;
    const std::uint16_t mps = t.p->max_packet;
    std::uint32_t packets = bytes == 0 ? 1 : (bytes + mps - 1) / mps;
    if (in)
      bytes = packets * mps; // whole packets: the room checked in start()
    if (packets > max_packets) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    const std::byte* at = in ? t.buffer.bytes().data() + t.buffer.size() : t.buffer.bytes().data();
    const bool aligned = t.buffer.empty() || reinterpret_cast<std::uintptr_t>(at) % 4 == 0;
    const auto dir = in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
    std::expected<dma_addr, machine::dma_error> a;
    if (aligned && !t.buffer.empty()) {
      a = dma_->map(t.buffer, dir);
      if (a) {
        ch.mapped_lease = true;
        a = dma_addr{a->value + static_cast<std::uint64_t>(at - t.buffer.bytes().data())};
      }
    } else {
      if (bytes > bounce_bytes) {
        finish(c, std::unexpected(io::error::invalid_argument));
        return;
      }
      ++stats_.bounced;
      if (!in && bytes > 0)
        std::memcpy(bufs_[c].bounce, at, bytes);
      ch.buf = lease::borrow(std::span<std::byte>(bufs_[c].bounce));
      a = dma_->map(ch.buf, dir);
      if (a)
        ch.mapped_small = true;
      ch.bounced = true;
    }
    if (!a) {
      ++stats_.dma_map_failures;
      ch.buf.reset();
      ch.mapped_lease = false;
      finish(c, std::unexpected(io::error::no_buffer_space));
      return;
    }
    if (a->value > 0xffffffffull - bytes) {
      end_stage(c);
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    ch.in = in;
    program(c, in, bytes, packets, toggle ? bits::pid_data1 : bits::pid_data0, *a);
  }

  void program(unsigned c, bool in, std::uint32_t bytes, std::uint32_t packets, std::uint32_t pid,
               dma_addr a) noexcept {
    chan& ch = ch_[c];
    const usb::pipe& p = *ch.t->p;
    ch.bytes = bytes;
    ch.packets = packets;
    ++stats_.stages;
    std::uint32_t hcchar =
        p.max_packet | (std::uint32_t{p.endpoint} << bits::hcchar_epnum_shift) |
        (in ? bits::hcchar_epdir_in : 0) | (std::uint32_t(p.type) << bits::hcchar_eptype_shift) |
        bits::hcchar_mc_one | (std::uint32_t{p.address} << bits::hcchar_devaddr_shift);
    if (p.speed == usb::speed::low)
      hcchar |= bits::hcchar_lspddev;
    if (p.type == usb::transfer_type::interrupt && (r_.template read<reg::hfnum>().raw() & 1) == 0)
      hcchar |= bits::hcchar_oddfrm; // the next frame is odd
    write_ch(c, reg::hcint, bits::hcint_all);
    write_ch(c, reg::hcintmsk, bits::hcint_chhltd);
    write_ch(c, reg::hcsplt, 0);
    write_ch(c, reg::hctsiz,
             (bytes & bits::hctsiz_xfersize_mask) | (packets << bits::hctsiz_pktcnt_shift) |
                 (pid << bits::hctsiz_pid_shift));
    write_ch(c, reg::hcdma, static_cast<std::uint32_t>(a.value));
    r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() | (1u << c));
    barrier::dma_rmb(); // what was read of the buffer before, before it goes back
    barrier::dma_wmb(); // the stage's buffer before the channel starts reading it
    write_ch(c, reg::hcchar, hcchar | bits::hcchar_chena);
  }

  // The stage's buffers unmapped (after the channel halted); an IN through the bounce
  // buffer copied into the lease. Returns the bytes the stage moved.
  std::uint32_t end_stage(unsigned c) noexcept {
    chan& ch = ch_[c];
    const std::uint32_t tsiz = read_ch(c, reg::hctsiz);
    barrier::dma_rmb(); // the halt and the count before the buffer the device wrote
    const std::uint32_t left = tsiz & bits::hctsiz_xfersize_mask;
    std::uint32_t moved = ch.in ? (left <= ch.bytes ? ch.bytes - left : 0) : ch.bytes;
    const auto dir =
        ch.in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
    if (ch.mapped_lease)
      dma_->unmap(ch.t->buffer, dir);
    if (ch.mapped_small)
      dma_->unmap(ch.buf, dir);
    if (ch.bounced && ch.in && ch.stage != stage_kind::status) {
      usb::transfer& t = *ch.t;
      moved = std::min(moved, t.buffer.tailroom());
      std::memcpy(t.buffer.bytes().data() + t.buffer.size(), bufs_[c].bounce, moved);
    }
    ch.mapped_lease = ch.mapped_small = ch.bounced = false;
    ch.buf.reset();
    return moved;
  }
  // Packets the channel moved in this stage (PKTCNT counts down).
  std::uint32_t packets_moved(unsigned c) noexcept {
    const std::uint32_t left =
        (read_ch(c, reg::hctsiz) >> bits::hctsiz_pktcnt_shift) & bits::hctsiz_pktcnt_mask;
    return left <= ch_[c].packets ? ch_[c].packets - left : 0;
  }

  bool service_channel(unsigned c) noexcept {
    const std::uint32_t hcint = read_ch(c, reg::hcint);
    write_ch(c, reg::hcint, hcint); // acknowledged
    if (!(hcint & bits::hcint_chhltd))
      return false;
    chan& ch = ch_[c];
    if (ch.t == nullptr) {
      ++stats_.stray_halts;
      r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() & ~(1u << c));
      return true;
    }
    usb::transfer& t = *ch.t;
    usb::pipe& p = *t.p;
    const std::uint32_t pkts = packets_moved(c);
    const std::uint32_t moved = end_stage(c);
    // A halt this driver asked for ends the transfer (the core let go of the buffer),
    // unless the transfer had completed first (a bulk or interrupt transfer: its data is
    // delivered; a control stage that completed is still cut short).
    if (ch.halting &&
        (ch.lost || ch.stage != stage_kind::transfer || !(hcint & bits::hcint_xfercompl))) {
      if (ch.stage == stage_kind::transfer && ch.in)
        t.buffer.commit(std::min(moved, t.buffer.tailroom()));
      if (ch.stage == stage_kind::transfer && (pkts & 1))
        p.toggle = !p.toggle;
      ++(ch.lost ? stats_.port_losses : stats_.cancels);
      park(c);
      finish(c, std::unexpected(ch.lost ? io::error::not_connected : io::error::canceled));
      return true;
    }
    if (hcint & bits::hcint_xfercompl) {
      switch (ch.stage) {
      case stage_kind::setup:
        if (t.setup.length > 0)
          begin_data_stage(c);
        else
          begin_status(c);
        return true;
      case stage_kind::data:
        if (ch.in) {
          // The stage asked for whole packets; what came past wLength is not the answer.
          std::uint32_t n = moved;
          if (n > t.setup.length) {
            ++stats_.control_overruns;
            n = t.setup.length;
          }
          n = std::min(n, t.buffer.tailroom());
          t.buffer.commit(n);
          ch.moved = n;
        } else {
          ch.moved = ch.bytes;
        }
        begin_status(c);
        return true;
      case stage_kind::status:
        finish(c, std::size_t{ch.moved});
        return true;
      case stage_kind::transfer:
        if (pkts & 1)
          p.toggle = !p.toggle;
        if (ch.in) {
          t.buffer.commit(std::min(moved, t.buffer.tailroom()));
          finish(c, std::size_t{moved});
        } else {
          finish(c, std::size_t{ch.bytes});
        }
        return true;
      }
    }
    if (ch.stage == stage_kind::transfer && (pkts & 1))
      p.toggle = !p.toggle;
    if (ch.stage == stage_kind::transfer && ch.in)
      t.buffer.commit(std::min(moved, t.buffer.tailroom()));
    io::error e = io::error::io_failure;
    if (hcint & bits::hcint_stall) {
      ++stats_.stalls;
      // The endpoint is halted; CLEAR_FEATURE(ENDPOINT_HALT) restarts it at DATA0 (9.4.5),
      // and the class driver that sends it resets the pipe's toggle (cdc_ecm.hpp does).
      e = io::error::unsupported;
    } else if (hcint & bits::hcint_bblerr) {
      ++stats_.babble;
      e = io::error::message_too_long;
    } else if (hcint & bits::hcint_nak) {
      ++stats_.naks;
      e = p.type == usb::transfer_type::interrupt ? io::error::timed_out : io::error::io_failure;
    } else if (hcint & bits::hcint_ahberr) {
      ++stats_.ahb_errors;
    } else if (hcint & bits::hcint_datatglerr) {
      ++stats_.toggle_errors;
    } else if (hcint & bits::hcint_frmovrun) {
      ++stats_.frame_overruns;
      e = io::error::timed_out;
    } else {
      ++stats_.transaction_errors;
    }
    finish(c, std::unexpected(e));
    return true;
  }
  void begin_data_stage(unsigned c) noexcept {
    chan& ch = ch_[c];
    ch.stage = stage_kind::data;
    const bool in = ch.t->setup.in();
    begin_data(c, in, ch.t->setup.length, true);
  }
  // After a halt for a cancellation or a lost port: the channel's size and address are
  // pointed at its own buffer with nothing to move, so a core (or model) that still
  // services the old request moves nothing into memory that is no longer the device's.
  void park(unsigned c) noexcept {
    write_ch(c, reg::hctsiz, 0);
    write_ch(c, reg::hcdma, 0);
  }

  void finish(unsigned c, io::result<std::size_t> r) noexcept {
    chan& ch = ch_[c];
    usb::transfer* t = ch.t;
    r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() & ~(1u << c));
    write_ch(c, reg::hcintmsk, 0);
    ch = chan{};
    if (t != nullptr)
      q_.finish(*t, std::move(r));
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
};

} // namespace vtr::dwc2
