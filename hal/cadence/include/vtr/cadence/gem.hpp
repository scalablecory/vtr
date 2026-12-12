// The Cadence GEM (Gigabit Ethernet MAC, `cdns,gem`): the Ethernet controller of the Zynq
// UltraScale+ MPSoC (QEMU xlnx-zcu102), and of RP1 on the Raspberry Pi 5. Generic over a
// register bus (regs::bus: the block mapped, or a register model) and a DMA domain
// (machine::dma_domain, decision 0039). Written from the Zynq UltraScale+ TRM (UG1085,
// chapter 34, and its register reference) and checked against QEMU's model
// (hw/net/cadence_gem.c).
//
// gem_device is an io::packet_device and an io::event_source: poll() reclaims transmitted
// buffers, starts the transmitter again where it went idle with frames queued, resets the
// transmit ring after a transmit error, posts receive buffers and completes the waiting
// receive. Its interrupt (one level-triggered line for queue 0's receive and transmit
// causes) needs only `acknowledge()` (which clears the status: by reading it, or by
// writing it back on a GEM built with a clear-on-write status) and a poll.
//
// Descriptors are the 64-bit-address form (DMA configuration bit 30, needed: init fails
// with `unsupported` on a GEM built without 64-bit DMA), four words each: the buffer
// address's low word (receive: with the wrap bit 1 and the used bit 0), the control and
// status word, the address's high word, and a word unused here. Ownership is by the used
// bit: a receive descriptor is the device's while its used bit is clear, a transmit
// descriptor while its used bit is clear; the device sets it when done. There are no
// head or tail registers. Every descriptor of the receive ring can hold a buffer; the
// transmit ring holds at most n - 1 frames (one descriptor stays used, so the device
// always stops at the end of what was queued).
//
// The device stops at a receive descriptor it does not own and, as QEMU models it (and
// as the TRM permits), does not look at it again by itself; it then sets the receive
// status's "buffer not available" bit. The device runs concurrently with the driver (a
// bus master on silicon, QEMU's main loop thread), so whether it stopped is decided after
// the buffers are posted: if the bit is set then, the driver clears it and rewrites the
// network control register with receive enabled, which makes the device read the
// descriptor again (it stopped at the first one posted, or before it).
//
// Transmission starts with the network control register's start bit after every frame
// queued. A start written while the transmitter is still busy is ignored on silicon
// (UG1085), so poll() writes it again when frames are queued, the oldest is not done and
// the transmit status says the transmitter is idle. A transmit error (retry limit, an
// AXI error or response, an underrun) stops the transmitter with its queue pointer back
// at the ring's base: poll() sees the error in the transmit status, disables transmit,
// drops the frames still queued (counted), resets the ring and enables it again.
//
// A GEM may have priority queues besides queue 0 (design configuration 6). Each one the
// device has is pointed at a parked descriptor pair (a used receive descriptor with wrap,
// a used transmit descriptor with wrap) and its interrupts disabled: a queue left at
// address 0 would be read as a ring.
//
// What the device writes back is untrusted: a descriptor is read only where a buffer is
// posted, its length must fit the buffer, a frame not in one buffer (start and end of
// frame both set) is dropped with its continuations, and each drop is counted.
//
// Lifetime: the driver owns every posted lease until the device completes it, or until
// shutdown(), which disables the receiver and transmitter (and waits, bounded, for a
// frame being sent to finish) before releasing them.
//
// The rings are shared with the device while it runs: the domain must be cache coherent
// (QEMU is; on the ZynqMP the GEM is coherent only through the CCI with its AXI cache
// attributes set, which phase 15 checks). Coherent is not ordered: the device is a bus
// master outside the CPUs' inner-shareable domain, so the descriptor words and the
// doorbell are ordered with outer-shareable barriers (detail::dma_wmb and friends below).
#pragma once

#include <atomic>
#include <bit>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/phy/mdio.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::cadence {

static_assert(std::endian::native == std::endian::little,
              "GEM descriptors are stored in native order: little-endian CPUs only");

inline constexpr std::uint16_t gem_max_ring = 256; // descriptors per ring (the lease arrays)
inline constexpr std::uint16_t gem_min_ring = 2;
inline constexpr std::uint32_t gem_desc_bytes = 16; // 64-bit addressing, no timestamps
inline constexpr std::uint32_t gem_ring_align = 64;
// The receive buffer size the device is programmed with (DMA configuration bits 23:16, in
// 64-byte units), and the capacity a posted lease needs.
inline constexpr std::uint32_t gem_rx_buffer_bytes = 2048;
inline constexpr std::uint32_t gem_max_frame = 1514; // without FCS; no jumbo frames, no VLAN tag
inline constexpr unsigned gem_max_queues = 8;        // queue 0 and priority queues 1 to 7
// Bounded register waits (reads). Each is an MMIO exit under QEMU; on silicon an MDIO frame
// takes about 26 us at 2.5 MHz and a maximal frame about 12 us at 1 Gb/s.
inline constexpr std::uint32_t gem_mdio_polls = 100'000;
inline constexpr std::uint32_t gem_tx_stop_polls = 100'000;

namespace gem_reg {
using regs::access;
struct nwctrl : regs::reg<0x000, std::uint32_t, access::rw> {};
struct nwcfg : regs::reg<0x004, std::uint32_t, access::rw> {};
struct nwstatus : regs::reg<0x008, std::uint32_t, access::ro> {};
struct dmacfg : regs::reg<0x010, std::uint32_t, access::rw> {};
struct txstatus : regs::reg<0x014, std::uint32_t, access::w1c> {};
struct rxqbase : regs::reg<0x018, std::uint32_t, access::rw> {};
struct txqbase : regs::reg<0x01c, std::uint32_t, access::rw> {};
struct rxstatus : regs::reg<0x020, std::uint32_t, access::w1c> {};
struct isr : regs::reg<0x024, std::uint32_t, access::rc> {};
struct ier : regs::reg<0x028, std::uint32_t, access::wo> {};
struct idr : regs::reg<0x02c, std::uint32_t, access::wo> {};
struct imr : regs::reg<0x030, std::uint32_t, access::ro> {};
struct phymntnc : regs::reg<0x034, std::uint32_t, access::rw> {};
struct hashlo : regs::reg<0x080, std::uint32_t, access::rw> {};
struct hashhi : regs::reg<0x084, std::uint32_t, access::rw> {};
struct spaddr1lo : regs::reg<0x088, std::uint32_t, access::rw> {};
struct spaddr1hi : regs::reg<0x08c, std::uint32_t, access::rw> {};
struct modid : regs::reg<0x0fc, std::uint32_t, access::ro> {};
struct dcfg1 : regs::reg<0x280, std::uint32_t, access::ro> {};
struct dcfg6 : regs::reg<0x294, std::uint32_t, access::ro> {};
struct tbqph : regs::reg<0x4c8, std::uint32_t, access::rw> {};
struct rbqph : regs::reg<0x4d4, std::uint32_t, access::rw> {};
// Priority queue q (1 to 7): its interrupt status (read to clear), queue pointers and
// interrupt disable, at 4 * (q - 1) past these.
inline constexpr std::uint32_t q_isr = 0x400, q_txqbase = 0x440, q_rxqbase = 0x480, q_ier = 0x600,
                               q_idr = 0x620;
} // namespace gem_reg

namespace gem_bits {
inline constexpr std::uint32_t nwctrl_re = 1u << 2, nwctrl_te = 1u << 3, nwctrl_mpe = 1u << 4,
                               nwctrl_clrstat = 1u << 5, nwctrl_tstart = 1u << 9;
inline constexpr std::uint32_t nwcfg_speed100 = 1u << 0, nwcfg_fd = 1u << 1,
                               nwcfg_mcast_hash = 1u << 6, nwcfg_gige = 1u << 10,
                               nwcfg_fcs_remove = 1u << 17, nwcfg_mdc_shift = 18,
                               nwcfg_mdc_mask = 7u << 18, nwcfg_dbw_shift = 21,
                               nwcfg_dbw_mask = 3u << 21;
inline constexpr std::uint32_t nwstatus_mdio_idle = 1u << 2;
inline constexpr std::uint32_t dmacfg_addr64 = 1u << 30, dmacfg_rxbuf_shift = 16,
                               dmacfg_rx_pbuf_full = 3u << 8, dmacfg_tx_pbuf_full = 1u << 10,
                               dmacfg_burst16 = 0x10;
// Transmit status: the errors that stop the transmitter with its queue pointer back at
// the ring's base (retry limit exceeded, a frame corrupted by an AXI error, an underrun,
// an AXI response not OK); a late collision (half duplex only) is not one of them.
inline constexpr std::uint32_t txstatus_retry_limit = 1u << 2, txstatus_go = 1u << 3,
                               txstatus_amba_error = 1u << 4, txstatus_underrun = 1u << 6,
                               txstatus_resp_not_ok = 1u << 8, txstatus_all = 0x1ff,
                               txstatus_errors = txstatus_retry_limit | txstatus_amba_error |
                                                 txstatus_underrun | txstatus_resp_not_ok;
inline constexpr std::uint32_t rxstatus_bna = 1u << 0, rxstatus_all = 0xf;
inline constexpr std::uint32_t isr_rx_complete = 1u << 1, isr_rx_used = 1u << 2,
                               isr_tx_used = 1u << 3, isr_tx_complete = 1u << 7,
                               isr_rx_overrun = 1u << 10, isr_resp_not_ok = 1u << 11,
                               isr_all = 0x07ffffff;
// What init enables with cfg.interrupts: receive, the transmitter stopping (a used
// descriptor read: the end of what was queued) and frames sent, and the errors counted.
inline constexpr std::uint32_t isr_enabled = isr_rx_complete | isr_rx_used | isr_tx_used |
                                             isr_tx_complete | isr_rx_overrun | isr_resp_not_ok;
inline constexpr std::uint32_t mntnc_c22 = 1u << 30, mntnc_op_addr = 0u << 28,
                               mntnc_op_write = 1u << 28, mntnc_op_read = 2u << 28,
                               mntnc_op_read45 = 3u << 28, mntnc_phy_shift = 23,
                               mntnc_reg_shift = 18, mntnc_must = 2u << 16;
inline constexpr std::uint32_t modid_shift = 16, modid_mask = 0xfff;
// Design configuration 1 bit 23 (irq_read_clear): set, the interrupt status clears when
// read; clear, it clears when its bits are written back.
inline constexpr std::uint32_t dcfg1_dbw_shift = 25, dcfg1_irq_read_clear = 1u << 23,
                               dcfg6_addr64 = 1u << 23, dcfg6_queues = 0xfe;
// Descriptor words.
inline constexpr std::uint32_t rx_used = 1u << 0, rx_wrap = 1u << 1, rx_len_mask = 0x1fff,
                               rx_sof = 1u << 14, rx_eof = 1u << 15;
inline constexpr std::uint32_t tx_used = 1u << 31, tx_wrap = 1u << 30, tx_last = 1u << 15,
                               tx_len_mask = 0x3fff,
                               tx_errors = (1u << 29) | (1u << 27) | (1u << 26) | (7u << 20);
} // namespace gem_bits

// The MDC divider code (network configuration bits 20:18) for a GEM whose pclk runs at
// `hz`: the smallest divisor that keeps MDC at or below 2.5 MHz (IEEE 802.3 22.2.2.11),
// by the GEM's table (UG1085, network_config.mdc_clock_division: divisors 8, 16, 32, 48,
// 64, 96, 128 and 224 for a pclk up to 20, 40, 80, 120, 160, 240, 320 and 540 MHz).
// -1 for 0 Hz or a pclk above 540 MHz: no divisor fits.
constexpr int gem_mdc_divider(std::uint32_t hz) noexcept {
  constexpr std::uint32_t limit_mhz[] = {20, 40, 80, 120, 160, 240, 320, 540};
  if (hz == 0)
    return -1;
  for (int code = 0; code < 8; ++code)
    if (hz <= limit_mhz[code] * 1'000'000u)
      return code;
  return -1;
}

struct gem_config {
  std::uint16_t rx_ring = 256; // descriptors, 2 to gem_max_ring
  std::uint16_t tx_ring = 256;
  // Enable queue 0's receive and transmit causes (isr_enabled); false: the composition
  // polls.
  bool interrupts = true;
  // The station address; all zeros: the one in specific address 1 (QEMU puts the -nic
  // mac there; on a board, the firmware or the device tree's local-mac-address).
  io::mac_address mac{};
  // The GEM's pclk in Hz (the device tree's "pclk" clock), from which init sets the MDC
  // divider (gem_mdc_divider; a rate past 540 MHz is bad_config). 0: the divider is kept
  // as found (QEMU does not model MDC; on a board, firmware may have set it).
  std::uint32_t pclk_hz = 0;
};

struct gem_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0,
                tx_full = 0, // sends refused: every transmit descriptor in flight
      tx_errors = 0,         // transmitted descriptors with an error bit set
      rx_fragmented = 0,     // frames not in one buffer: dropped
      rx_bad_length = 0,     // write-backs of length 0 or past the buffer
      rx_copied = 0,         // frames copied into a caller lease too small to post
      rx_too_long = 0,       // frames larger than that lease: dropped
      rx_misaligned = 0,     // receive buffers whose address the GEM cannot take
      dma_map_failures = 0,  // sends refused and receive buffers held back
      rx_restarts = 0,       // receive re-enabled after the device stopped (ring full)
      tx_restarts = 0,       // transmit started again: frames queued, transmitter idle
      tx_resets = 0,         // transmit ring reset after a transmit error
      tx_dropped = 0,        // frames queued when the ring was reset: not sent
      interrupts = 0, rx_overruns = 0, bus_errors = 0, link_changes = 0, tx_stop_timeouts = 0;
};

enum class gem_init_error : std::uint8_t {
  bad_config,  // a ring size out of [gem_min_ring, gem_max_ring], or a pclk with no divider
  no_memory,   // `mem` too small or misaligned, crossing 4 GiB, or the domain cannot map it
  not_gem,     // the module ID is not a GEM's (an older MACB)
  unsupported, // no 64-bit DMA addressing, or priority queues past 7
  no_mac,      // no station address (zero or multicast)
  no_buffers,  // the pool could not fill the receive ring
};

namespace detail {
inline void store32(std::byte* p, std::uint32_t v) noexcept {
  *reinterpret_cast<volatile std::uint32_t*>(p) = v;
}
inline std::uint32_t load32(const std::byte* p) noexcept {
  return *reinterpret_cast<const volatile std::uint32_t*>(p);
}

// Ordering against the GEM, a bus master that reads and writes the rings in Normal
// memory and is told about them through Device-memory registers. On AArch64 the device
// is an observer in the outer-shareable domain, not the inner one the CPUs share, so a
// C++ fence (dmb ish) does not order for it; the barriers are the outer-shareable ones
// (in the Arm ARM a DMB orders Normal and Device accesses alike for the observers of the
// shareability domain it names), as Linux's dma_wmb/dma_rmb/__iowmb on arm64 are:
//  - dma_wmb (dmb oshst): descriptor words before the word that hands it to the device,
//    and the ring's stores before a doorbell (a Device store);
//  - dma_rmb (dmb oshld): a used bit read before the words and buffer it covers;
//  - dma_mb (dmb osh): the stores posting receive buffers before the read of the receive
//    status that decides whether the device stopped (a store, then a load: only a full
//    barrier orders them).
// x86-64 orders stores with stores and loads with loads (a compiler barrier is enough for
// write-back memory and uncached registers); a store before a load needs mfence. Other
// architectures get a sequentially consistent fence: correct for the CPUs, a phase 15
// item for any device there.
inline void dma_wmb() noexcept {
#if defined(__aarch64__)
  asm volatile("dmb oshst" ::: "memory");
#elif defined(__x86_64__)
  std::atomic_signal_fence(std::memory_order_seq_cst);
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}
inline void dma_rmb() noexcept {
#if defined(__aarch64__)
  asm volatile("dmb oshld" ::: "memory");
#elif defined(__x86_64__)
  std::atomic_signal_fence(std::memory_order_seq_cst);
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}
inline void dma_mb() noexcept {
#if defined(__aarch64__)
  asm volatile("dmb osh" ::: "memory");
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}
} // namespace detail

// The GEM's MDIO management port (the PHY maintenance register) as a phy::mdio_bus and
// phy::mdio45_bus: clause 22 frames (start 01) and clause 45 address, read and write frames
// (start 00). Each access waits, bounded, for the port to be idle before and after.
// enable() sets the management port enable bit; gem_device::init sets it too.
template <regs::bus B>
class gem_mdio {
public:
  constexpr gem_mdio() noexcept = default;
  explicit gem_mdio(B bus) noexcept : r_(bus) {}

  void enable() noexcept {
    r_.template write<gem_reg::nwctrl>(r_.template read<gem_reg::nwctrl>().raw() |
                                       gem_bits::nwctrl_mpe);
  }

  std::expected<std::uint16_t, phy::mdio_error> read(std::uint8_t phy, std::uint8_t reg) noexcept {
    if (phy > phy::max_address || reg > phy::max_c22_register)
      return std::unexpected(phy::mdio_error::bad_frame);
    return frame(gem_bits::mntnc_c22 | gem_bits::mntnc_op_read | field(phy, reg));
  }
  std::expected<void, phy::mdio_error> write(std::uint8_t phy, std::uint8_t reg,
                                             std::uint16_t v) noexcept {
    if (phy > phy::max_address || reg > phy::max_c22_register)
      return std::unexpected(phy::mdio_error::bad_frame);
    return done(frame(gem_bits::mntnc_c22 | gem_bits::mntnc_op_write | field(phy, reg) | v));
  }
  std::expected<std::uint16_t, phy::mdio_error> read45(std::uint8_t port, std::uint8_t devad,
                                                       std::uint16_t reg) noexcept {
    if (port > phy::max_address || devad > phy::max_address)
      return std::unexpected(phy::mdio_error::bad_frame);
    if (auto a = frame(gem_bits::mntnc_op_addr | field(port, devad) | reg); !a)
      return a;
    return frame(gem_bits::mntnc_op_read45 | field(port, devad));
  }
  std::expected<void, phy::mdio_error> write45(std::uint8_t port, std::uint8_t devad,
                                               std::uint16_t reg, std::uint16_t v) noexcept {
    if (port > phy::max_address || devad > phy::max_address)
      return std::unexpected(phy::mdio_error::bad_frame);
    if (auto a = frame(gem_bits::mntnc_op_addr | field(port, devad) | reg); !a)
      return done(a);
    return done(frame(gem_bits::mntnc_op_write | field(port, devad) | v));
  }

private:
  static constexpr std::uint32_t field(std::uint8_t a, std::uint8_t r) noexcept {
    return (std::uint32_t{a} << gem_bits::mntnc_phy_shift) |
           (std::uint32_t{r} << gem_bits::mntnc_reg_shift) | gem_bits::mntnc_must;
  }
  static std::expected<void, phy::mdio_error>
  done(std::expected<std::uint16_t, phy::mdio_error> r) noexcept {
    if (!r)
      return std::unexpected(r.error());
    return {};
  }
  bool idle() noexcept {
    for (std::uint32_t i = 0; i < gem_mdio_polls; ++i)
      if (r_.template read<gem_reg::nwstatus>().raw() & gem_bits::nwstatus_mdio_idle)
        return true;
    return false;
  }
  std::expected<std::uint16_t, phy::mdio_error> frame(std::uint32_t v) noexcept {
    if (!idle())
      return std::unexpected(phy::mdio_error::timeout);
    r_.template write<gem_reg::phymntnc>(v);
    if (!idle())
      return std::unexpected(phy::mdio_error::timeout);
    return static_cast<std::uint16_t>(r_.template read<gem_reg::phymntnc>().raw());
  }
  regs::block<B> r_{};
};

template <regs::bus B, machine::dma_domain Dma>
class gem_device {
  static_assert(Dma::coherent, "cadence::gem_device needs a cache-coherent DMA domain");

public:
  gem_device() noexcept = default;
  gem_device(const gem_device&) = delete;
  gem_device& operator=(const gem_device&) = delete;
  ~gem_device() { shutdown(); }

  // DMA bytes for both rings and the parked descriptors of the priority queues.
  static constexpr std::size_t memory_needed(std::uint16_t rx_ring,
                                             std::uint16_t tx_ring) noexcept {
    return (std::size_t{rx_ring} + tx_ring + 2) * gem_desc_bytes;
  }

  // Quiesces the controller (UG1085 34.2: receiver and transmitter off, interrupts
  // disabled, status cleared, statistics cleared), checks it is a GEM with 64-bit DMA,
  // sets the station address (cfg.mac, or specific address 1 as found), the network
  // configuration (full duplex gigabit until set_link says otherwise, FCS stripped, every
  // multicast through the hash, the data bus width the design has), DMA (2048-byte receive
  // buffers, 64-bit addressing), the rings, the parked priority queues, fills the receive
  // ring from `rx_pool` (rx_ring buffers of at least gem_rx_buffer_bytes), enables the
  // management port (MDC from cfg.pclk_hz), receiver and transmitter, then the interrupts
  // (isr_enabled) if cfg.interrupts. `mem`: memory_needed bytes, gem_ring_align aligned, mapped for
  // the device once (map_static) until shutdown, within one 4 GiB window.
  std::expected<void, gem_init_error> init(B bus, Dma& dma, std::span<std::byte> mem,
                                           buffer_pool& rx_pool, const gem_config& cfg) noexcept {
    shutdown();
    if (!valid_ring(cfg.rx_ring) || !valid_ring(cfg.tx_ring) ||
        (cfg.pclk_hz != 0 && gem_mdc_divider(cfg.pclk_hz) < 0))
      return std::unexpected(gem_init_error::bad_config);
    if (mem.size() < memory_needed(cfg.rx_ring, cfg.tx_ring) ||
        reinterpret_cast<std::uintptr_t>(mem.data()) % gem_ring_align != 0)
      return std::unexpected(gem_init_error::no_memory);
    r_ = regs::block<B>(bus);
    dma_ = &dma;
    cfg_ = cfg;
    const std::uint32_t mid =
        (r_.template read<gem_reg::modid>().raw() >> gem_bits::modid_shift) & gem_bits::modid_mask;
    if (mid < 2)
      return std::unexpected(gem_init_error::not_gem);
    const std::uint32_t dcfg6 = r_.template read<gem_reg::dcfg6>().raw();
    if (!(dcfg6 & gem_bits::dcfg6_addr64))
      return std::unexpected(gem_init_error::unsupported);
    queues_ = dcfg6 & gem_bits::dcfg6_queues;
    const std::uint32_t dcfg1 = r_.template read<gem_reg::dcfg1>().raw();
    isr_write_clear_ = !(dcfg1 & gem_bits::dcfg1_irq_read_clear);
    started_ = true;
    quiesce();

    mac_ = cfg.mac;
    if (mac_ == io::mac_address{}) {
      const std::uint32_t lo = r_.template read<gem_reg::spaddr1lo>().raw();
      const std::uint32_t hi = r_.template read<gem_reg::spaddr1hi>().raw();
      for (int i = 0; i < 4; ++i)
        mac_.bytes[i] = static_cast<std::uint8_t>(lo >> (8 * i));
      mac_.bytes[4] = static_cast<std::uint8_t>(hi);
      mac_.bytes[5] = static_cast<std::uint8_t>(hi >> 8);
    }
    if (mac_ == io::mac_address{} || mac_.is_multicast())
      return fail(gem_init_error::no_mac);
    // Low then high: the high word's write makes the address active.
    r_.template write<gem_reg::spaddr1lo>(
        std::uint32_t{mac_.bytes[0]} | (std::uint32_t{mac_.bytes[1]} << 8) |
        (std::uint32_t{mac_.bytes[2]} << 16) | (std::uint32_t{mac_.bytes[3]} << 24));
    r_.template write<gem_reg::spaddr1hi>(std::uint32_t{mac_.bytes[4]} |
                                          (std::uint32_t{mac_.bytes[5]} << 8));
    // Every multicast group (mDNS, IPv6 neighbour discovery): all 64 hash buckets.
    r_.template write<gem_reg::hashlo>(0xffffffffu);
    r_.template write<gem_reg::hashhi>(0xffffffffu);
    const std::uint32_t dbw_def = (dcfg1 >> gem_bits::dcfg1_dbw_shift) & 7;
    const std::uint32_t dbw = dbw_def >= 4 ? 2 : dbw_def >= 2 ? 1 : 0; // 128, 64, 32 bits
    // MDC at or below 2.5 MHz from the pclk given, else the divider as found.
    const std::uint32_t mdc =
        cfg.pclk_hz != 0
            ? static_cast<std::uint32_t>(gem_mdc_divider(cfg.pclk_hz)) << gem_bits::nwcfg_mdc_shift
            : r_.template read<gem_reg::nwcfg>().raw() & gem_bits::nwcfg_mdc_mask;
    nwcfg_ = mdc | (dbw << gem_bits::nwcfg_dbw_shift) | gem_bits::nwcfg_fcs_remove |
             gem_bits::nwcfg_mcast_hash | gem_bits::nwcfg_fd | gem_bits::nwcfg_gige;
    r_.template write<gem_reg::nwcfg>(nwcfg_);
    r_.template write<gem_reg::dmacfg>(
        gem_bits::dmacfg_addr64 | ((gem_rx_buffer_bytes / 64) << gem_bits::dmacfg_rxbuf_shift) |
        gem_bits::dmacfg_rx_pbuf_full | gem_bits::dmacfg_tx_pbuf_full | gem_bits::dmacfg_burst16);

    // The span mapped is the one kept and later unmapped, kept before its address is
    // checked, so a translating domain's unusable mapping is ended by fail() too.
    const auto ring_mem = mem.first(memory_needed(cfg.rx_ring, cfg.tx_ring));
    const auto mapped = dma.map_static(ring_mem);
    if (!mapped)
      return fail(gem_init_error::no_memory);
    mem_ = ring_mem;
    if (mapped->value % gem_ring_align != 0 ||
        (mapped->value >> 32) != ((mapped->value + ring_mem.size() - 1) >> 32))
      return fail(gem_init_error::no_memory);
    mem_dma_ = *mapped;
    std::memset(mem_.data(), 0, mem_.size());
    rx_ring_ = mem_.data();
    tx_ring_ = rx_ring_ + std::size_t{cfg.rx_ring} * gem_desc_bytes;
    park_ = tx_ring_ + std::size_t{cfg.tx_ring} * gem_desc_bytes;
    rxn_ = cfg.rx_ring;
    txn_ = cfg.tx_ring;
    rx_next_ = rx_tail_ = rx_count_ = tx_clean_ = tx_tail_ = 0;
    spare_count_ = 0;
    discarding_ = false;

    // Every descriptor the driver's: receive used, transmit used; wrap on the last.
    for (std::uint16_t i = 0; i < rxn_; ++i)
      detail::store32(rx_desc(i), gem_bits::rx_used | (i + 1 == rxn_ ? gem_bits::rx_wrap : 0));
    for (std::uint16_t i = 0; i < txn_; ++i)
      detail::store32(tx_desc(i) + 4, gem_bits::tx_used | (i + 1 == txn_ ? gem_bits::tx_wrap : 0));
    // The parked pair for the priority queues.
    const std::uint64_t park_dma = static_dma(park_);
    detail::store32(park_,
                    static_cast<std::uint32_t>(park_dma) | gem_bits::rx_used | gem_bits::rx_wrap);
    detail::store32(park_ + 8, static_cast<std::uint32_t>(park_dma >> 32));
    detail::store32(park_ + gem_desc_bytes + 4, gem_bits::tx_used | gem_bits::tx_wrap);
    const std::uint32_t hi = static_cast<std::uint32_t>(mem_dma_.value >> 32);
    r_.template write<gem_reg::rbqph>(hi);
    r_.template write<gem_reg::tbqph>(hi);
    r_.template write<gem_reg::rxqbase>(static_cast<std::uint32_t>(static_dma(rx_ring_)));
    r_.template write<gem_reg::txqbase>(static_cast<std::uint32_t>(static_dma(tx_ring_)));
    for (unsigned q = 1; q < gem_max_queues; ++q)
      if (queues_ & (1u << q)) {
        write_at(gem_reg::q_rxqbase + 4 * (q - 1), static_cast<std::uint32_t>(park_dma));
        write_at(gem_reg::q_txqbase + 4 * (q - 1),
                 static_cast<std::uint32_t>(park_dma + gem_desc_bytes));
      }

    for (std::uint16_t i = 0; i < rxn_; ++i) {
      vtr::lease l = rx_pool.try_acquire();
      if (l.empty() || l.capacity() < gem_rx_buffer_bytes)
        return fail(gem_init_error::no_buffers); // `l` goes back to its pool here
      spares_[spare_count_++] = std::move(l);
    }
    refill(); // before the receiver is on: the buffers the domain refuses wait as spares
    nwctrl_ = gem_bits::nwctrl_mpe | gem_bits::nwctrl_te | gem_bits::nwctrl_re;
    detail::dma_wmb(); // the rings before the device reads them
    r_.template write<gem_reg::nwctrl>(nwctrl_);
    ready_ = true;
    if (cfg.interrupts)
      r_.template write<gem_reg::ier>(gem_bits::isr_enabled);
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
  [[nodiscard]] const gem_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint16_t rx_ring_size() const noexcept { return rxn_; }
  [[nodiscard]] std::uint16_t tx_ring_size() const noexcept { return txn_; }
  [[nodiscard]] std::uint16_t rx_posted() const noexcept { return rx_count_; }
  [[nodiscard]] std::uint16_t tx_in_flight() const noexcept {
    return ring_count(tx_clean_, tx_tail_, txn_);
  }
  [[nodiscard]] bool memory_mapped() const noexcept { return !mem_.empty(); }
  // Priority queues the design has (bit q for queue q), as init read them.
  [[nodiscard]] std::uint32_t priority_queues() const noexcept { return queues_; }

  // The management port, for the PHY drivers (phy::c22_phy over it).
  [[nodiscard]] gem_mdio<B> mdio() noexcept { return gem_mdio<B>(r_.bus()); }

  // The MAC follows the PHY's resolved mode: speed (10, 100 or 1000 Mb/s) and duplex in
  // the network configuration. A link down changes nothing (the MAC keeps its last mode).
  // Returns whether the mode changed. On a board the GEM's transmit clock must follow the
  // speed too (125, 25 or 2.5 MHz): that is the clock controller's, not this driver's.
  bool set_link(const phy::link_status& s) noexcept {
    if (!ready_ || !s.up)
      return false;
    std::uint32_t v =
        nwcfg_ & ~(gem_bits::nwcfg_gige | gem_bits::nwcfg_speed100 | gem_bits::nwcfg_fd);
    if (s.mbps >= 1000)
      v |= gem_bits::nwcfg_gige;
    else if (s.mbps == 100)
      v |= gem_bits::nwcfg_speed100;
    if (s.full_duplex)
      v |= gem_bits::nwcfg_fd;
    if (v == nwcfg_)
      return false;
    nwcfg_ = v;
    r_.template write<gem_reg::nwcfg>(v);
    ++stats_.link_changes;
    return true;
  }
  [[nodiscard]] std::uint32_t network_config() const noexcept { return nwcfg_; }

  // The interrupt line's handler: reads queue 0's interrupt status and clears it (the
  // read does on a GEM built read-to-clear, QEMU's; on one built clear-on-write, design
  // configuration 1 bit 23 clear, the causes read are written back), so the line drops,
  // and counts the causes; the work is poll()'s. Returns the causes.
  std::uint32_t acknowledge() noexcept {
    if (!started_)
      return 0;
    const std::uint32_t v = r_.template read<gem_reg::isr>().raw();
    if (v != 0 && isr_write_clear_)
      write_at(gem_reg::isr::offset, v);
    if (v != 0)
      ++stats_.interrupts;
    if (v & gem_bits::isr_rx_overrun)
      ++stats_.rx_overruns;
    if (v & gem_bits::isr_resp_not_ok)
      ++stats_.bus_errors;
    return v;
  }

  // Disables the receiver and transmitter (waiting, bounded, for a frame being sent),
  // then releases every buffer and the ring memory; a waiting receive completes with
  // error::closed at the next poll.
  void shutdown() noexcept {
    if (!started_)
      return;
    quiesce();
    release_all();
  }

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
    return {this, std::move(l), tok};
  }

  // Takes ownership of `l` (one frame, 1 to gem_max_frame bytes) and queues it. Fails with
  // closed when the device is not running, message_too_long for a size out of range,
  // no_buffer_space when the ring is full or the domain cannot map the lease; the lease is
  // released then.
  io::result<void> try_transmit(vtr::lease l) noexcept {
    if (!ready_)
      return std::unexpected(io::error::closed);
    reclaim_tx();
    if (l.size() == 0 || l.size() > gem_max_frame)
      return std::unexpected(io::error::message_too_long);
    if (tx_in_flight() + 1 >= txn_) {
      ++stats_.tx_full;
      return std::unexpected(io::error::no_buffer_space);
    }
    const auto mapped = dma_->map(l, machine::dma_direction::to_device);
    if (!mapped) {
      ++stats_.dma_map_failures;
      return std::unexpected(io::error::no_buffer_space);
    }
    const std::uint16_t s = tx_tail_;
    std::byte* d = tx_desc(s);
    detail::store32(d, static_cast<std::uint32_t>(mapped->value));
    detail::store32(d + 8, static_cast<std::uint32_t>(mapped->value >> 32));
    detail::dma_wmb(); // the address before ownership
    detail::store32(d + 4, static_cast<std::uint32_t>(l.size()) | gem_bits::tx_last |
                               (s + 1 == txn_ ? gem_bits::tx_wrap : 0));
    tx_lease_[s] = std::move(l);
    tx_tail_ = next(s, txn_);
    detail::dma_wmb(); // the descriptor before the start
    r_.template write<gem_reg::nwctrl>(nwctrl_ | gem_bits::nwctrl_tstart);
    ++stats_.tx_frames;
    return {};
  }

  // --- event_source ----------------------------------------------------------------------
  bool poll() noexcept {
    bool progress = false;
    if (ready_) {
      progress = reclaim_tx();
      if (tx_clean_ != tx_tail_ && check_tx())
        progress = true;
      if (spare_count_ > 0 && refill())
        progress = true;
    }
    if (waiter_ && (waiter_->canceled_ || !ready_ || rx_available())) {
      receive_awaiter* w = waiter_;
      std::optional<io::completion<std::size_t>> r;
      if (!w->canceled_ && ready_) {
        r = take_rx(w->l_);
        if (!r) // only dropped write-backs: keep waiting
          return true;
      } else if (!w->canceled_) {
        r = io::completion<std::size_t>{std::unexpected(io::error::closed), std::move(w->l_)};
      }
      waiter_ = nullptr;
      w->reg_.unregister();
      if (r)
        w->result_ = std::move(*r);
      w->done_ = true;
      w->h_.resume();
      progress = true;
    }
    return progress;
  }

  class receive_awaiter {
  public:
    receive_awaiter(gem_device* d, vtr::lease l, io::cancel_token t) noexcept
        : d_(d), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter() {
      if (d_->waiter_ == this)
        d_->waiter_ = nullptr;
    }
    bool await_ready() noexcept {
      if (t_.requested()) {
        canceled_ = true;
        return true;
      }
      if (!d_->ready_)
        return true;
      if (d_->waiter_ != nullptr) {
        // One receive at a time: a second fails at once with its lease.
        result_ = {std::unexpected(io::error::no_buffer_space), std::move(l_)};
        done_ = true;
        return true;
      }
      if (d_->rx_available())
        if (auto r = d_->take_rx(l_)) {
          result_ = std::move(*r);
          done_ = true;
          return true;
        }
      return false;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      h_ = h;
      d_->waiter_ = this;
      reg_.self = this;
      t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
        // Completed at the next poll(); cancellation callbacks never resume.
        static_cast<hook*>(r)->self->canceled_ = true;
      });
    }
    io::completion<std::size_t> await_resume() noexcept {
      if (done_ && !canceled_)
        return std::move(result_);
      return {std::unexpected(canceled_ ? io::error::canceled : io::error::closed), std::move(l_)};
    }

  private:
    friend class gem_device;
    struct hook : io::cancel_registration {
      receive_awaiter* self = nullptr;
    };
    gem_device* d_;
    vtr::lease l_;
    io::cancel_token t_;
    hook reg_;
    std::coroutine_handle<> h_{};
    io::completion<std::size_t> result_{std::unexpected(io::error::closed), {}};
    bool done_ = false;
    bool canceled_ = false;
  };

private:
  static constexpr bool valid_ring(std::uint16_t n) noexcept {
    return n >= gem_min_ring && n <= gem_max_ring;
  }
  static constexpr std::uint16_t next(std::uint16_t i, std::uint16_t n) noexcept {
    return static_cast<std::uint16_t>(i + 1 == n ? 0 : i + 1);
  }
  static constexpr std::uint16_t prev(std::uint16_t i, std::uint16_t n) noexcept {
    return static_cast<std::uint16_t>(i == 0 ? n - 1 : i - 1);
  }
  static constexpr std::uint16_t ring_count(std::uint16_t from, std::uint16_t to,
                                            std::uint16_t n) noexcept {
    return n == 0 ? 0 : static_cast<std::uint16_t>(to >= from ? to - from : n - from + to);
  }
  std::byte* rx_desc(std::uint16_t i) const noexcept {
    return rx_ring_ + std::size_t{i} * gem_desc_bytes;
  }
  std::byte* tx_desc(std::uint16_t i) const noexcept {
    return tx_ring_ + std::size_t{i} * gem_desc_bytes;
  }
  [[nodiscard]] std::uint64_t static_dma(const std::byte* p) const noexcept {
    return mem_dma_.value + static_cast<std::uint64_t>(p - mem_.data());
  }
  void write_at(std::uint32_t off, std::uint32_t v) noexcept {
    r_.bus().template write<std::uint32_t>(off, v);
  }
  std::uint32_t read_at(std::uint32_t off) noexcept {
    return r_.bus().template read<std::uint32_t>(off);
  }

  // Receiver, transmitter and management port off (a frame being sent is waited for,
  // bounded: a timeout is counted), every interrupt disabled, the status registers and
  // statistics cleared. There is no reset bit: this is the TRM's initialization sequence.
  void quiesce() noexcept {
    r_.template write<gem_reg::nwctrl>(0);
    wait_tx_stopped();
    r_.template write<gem_reg::idr>(gem_bits::isr_all);
    for (unsigned q = 1; q < gem_max_queues; ++q)
      if (queues_ & (1u << q)) {
        write_at(gem_reg::q_idr + 4 * (q - 1), 0xffffffffu);
        (void)read_at(gem_reg::q_isr + 4 * (q - 1));
        if (isr_write_clear_)
          write_at(gem_reg::q_isr + 4 * (q - 1), 0xffffffffu);
      }
    r_.template write<gem_reg::txstatus>(gem_bits::txstatus_all);
    r_.template write<gem_reg::rxstatus>(gem_bits::rxstatus_all);
    (void)r_.template read<gem_reg::isr>();
    if (isr_write_clear_)
      write_at(gem_reg::isr::offset, gem_bits::isr_all);
    r_.template write<gem_reg::nwctrl>(gem_bits::nwctrl_clrstat);
    ready_ = false;
  }
  // Waits, bounded, for the transmitter to finish the frame it is sending once transmit
  // is disabled; a timeout is counted.
  void wait_tx_stopped() noexcept {
    bool stopped = false;
    for (std::uint32_t i = 0; i < gem_tx_stop_polls && !stopped; ++i)
      stopped = !(r_.template read<gem_reg::txstatus>().raw() & gem_bits::txstatus_go);
    if (!stopped)
      ++stats_.tx_stop_timeouts;
  }

  // Frames are queued and the oldest is not done: the transmitter is still sending, has
  // gone idle with the start lost, or stopped on an error. One status read decides.
  // Returns whether the ring was reset (buffers went back); a start written again is not
  // progress (the device may not have moved yet: no spin on it).
  bool check_tx() noexcept {
    const std::uint32_t st = r_.template read<gem_reg::txstatus>().raw();
    if (st & gem_bits::txstatus_errors) {
      reset_tx();
      return true;
    }
    if (!(st & gem_bits::txstatus_go)) {
      r_.template write<gem_reg::nwctrl>(nwctrl_ | gem_bits::nwctrl_tstart);
      ++stats_.tx_restarts;
    }
    return false;
  }
  // After a transmit error: the device's queue pointer is back at the ring's base (or
  // anywhere: it is not trusted). Transmit off (the frame in progress waited for), every
  // queued frame dropped (one the device completed is reclaimed as usual), the ring all
  // driver-owned again and its base rewritten, the status cleared, transmit on.
  void reset_tx() noexcept {
    ++stats_.tx_resets;
    r_.template write<gem_reg::nwctrl>(nwctrl_ & ~gem_bits::nwctrl_te);
    wait_tx_stopped();
    (void)reclaim_tx();
    for (; tx_clean_ != tx_tail_; tx_clean_ = next(tx_clean_, txn_)) {
      ++stats_.tx_dropped;
      release(tx_lease_[tx_clean_], machine::dma_direction::to_device);
    }
    for (std::uint16_t i = 0; i < txn_; ++i) {
      detail::store32(tx_desc(i), 0);
      detail::store32(tx_desc(i) + 8, 0);
      detail::store32(tx_desc(i) + 4, gem_bits::tx_used | (i + 1 == txn_ ? gem_bits::tx_wrap : 0));
    }
    tx_clean_ = tx_tail_ = 0;
    r_.template write<gem_reg::txstatus>(gem_bits::txstatus_all);
    r_.template write<gem_reg::txqbase>(static_cast<std::uint32_t>(static_dma(tx_ring_)));
    detail::dma_wmb(); // the ring before transmit is enabled again
    r_.template write<gem_reg::nwctrl>(nwctrl_);
  }

  std::unexpected<gem_init_error> fail(gem_init_error e) noexcept {
    quiesce();
    release_all();
    return std::unexpected(e);
  }
  void release_all() noexcept {
    for (std::uint16_t s = 0; s < gem_max_ring; ++s) {
      release(rx_lease_[s], machine::dma_direction::from_device);
      release(tx_lease_[s], machine::dma_direction::to_device);
      spares_[s].reset(); // never mapped
    }
    spare_count_ = 0;
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    ready_ = false;
    started_ = false;
    rxn_ = txn_ = 0;
    rx_next_ = rx_tail_ = rx_count_ = tx_clean_ = tx_tail_ = 0;
  }
  void release(vtr::lease& l, machine::dma_direction dir) noexcept {
    if (l.empty())
      return;
    dma_->unmap(l, dir);
    l.reset();
  }

  // Posts spares at rx_tail_ while the ring has room; a lease the domain refuses stays a
  // spare for the next poll (one attempt per poll, never a loop); one the GEM cannot
  // address (not 8-byte aligned: the low bits of the word are flags) goes back to its
  // pool. Then, if the device has stopped (receive status "buffer not available": it read
  // a descriptor it did not own, which can only be the first one posted here or the one
  // before it), receive is enabled again so it reads it. The check comes after the posts:
  // the device runs while they are made and may stop at the first one just before it is
  // written (P13BG-1); a check made before posting would miss that stop for good.
  bool refill() noexcept {
    bool posted = false;
    while (spare_count_ > 0 && rx_count_ < rxn_) {
      vtr::lease& l = spares_[spare_count_ - 1];
      l.clear();
      const auto mapped = dma_->map(l, machine::dma_direction::from_device);
      if (!mapped) {
        ++stats_.dma_map_failures;
        break;
      }
      if (mapped->value % 8 != 0) {
        ++stats_.rx_misaligned;
        dma_->unmap(l, machine::dma_direction::from_device);
        l.reset();
        --spare_count_;
        continue;
      }
      std::byte* d = rx_desc(rx_tail_);
      detail::store32(d + 8, static_cast<std::uint32_t>(mapped->value >> 32));
      detail::store32(d + 4, 0);
      detail::dma_wmb(); // the rest before ownership
      detail::store32(d, static_cast<std::uint32_t>(mapped->value) |
                             (rx_tail_ + 1 == rxn_ ? gem_bits::rx_wrap : 0));
      rx_lease_[rx_tail_] = std::move(l);
      --spare_count_;
      rx_tail_ = next(rx_tail_, rxn_);
      ++rx_count_;
      posted = true;
    }
    if (posted && ready_) {
      // The posts visible before the status is read: if the device read the first one
      // before it was written, the bit is set by then.
      detail::dma_mb();
      if (r_.template read<gem_reg::rxstatus>().raw() & gem_bits::rxstatus_bna) {
        // Cleared first: a stop after the restart (the device found another descriptor
        // it does not own) sets it again for the next refill.
        r_.template write<gem_reg::rxstatus>(gem_bits::rxstatus_bna);
        r_.template write<gem_reg::nwctrl>(nwctrl_);
        ++stats_.rx_restarts;
      }
    }
    return posted;
  }
  bool reclaim_tx() noexcept {
    bool any = false;
    while (tx_clean_ != tx_tail_) {
      const std::uint32_t w1 = detail::load32(tx_desc(tx_clean_) + 4);
      if (!(w1 & gem_bits::tx_used))
        break;
      detail::dma_rmb(); // done with the buffer before it is handed on
      if (w1 & gem_bits::tx_errors)
        ++stats_.tx_errors;
      release(tx_lease_[tx_clean_], machine::dma_direction::to_device);
      tx_clean_ = next(tx_clean_, txn_);
      any = true;
    }
    return any;
  }
  // A posted descriptor at rx_next_ the device has completed. Descriptors not posted are
  // never read: a write-back there is not the device's to make.
  [[nodiscard]] bool rx_available() const noexcept {
    return ready_ && rx_count_ != 0 && (detail::load32(rx_desc(rx_next_)) & gem_bits::rx_used);
  }
  // Consumes completed descriptors until one holds a frame to deliver, which completes
  // with `fresh` posted (or filled by copying); dropped write-backs put their buffers
  // back. nullopt, `fresh` untouched, if none was deliverable.
  std::optional<io::completion<std::size_t>> take_rx(vtr::lease& fresh) noexcept {
    std::optional<io::completion<std::size_t>> out;
    bool consumed = false;
    while (!out && rx_available()) {
      detail::dma_rmb(); // used before the other words and the buffer
      const std::uint16_t s = rx_next_;
      const std::uint32_t w1 = detail::load32(rx_desc(s) + 4);
      vtr::lease filled = std::move(rx_lease_[s]);
      dma_->unmap(filled, machine::dma_direction::from_device);
      rx_next_ = next(s, rxn_);
      --rx_count_;
      consumed = true;
      const bool sof = w1 & gem_bits::rx_sof, eof = w1 & gem_bits::rx_eof;
      if (discarding_ || !sof || !eof) { // a frame over several buffers: dropped whole
        if (!discarding_)
          ++stats_.rx_fragmented;
        discarding_ = !eof;
        spares_[spare_count_++] = std::move(filled);
        continue;
      }
      const std::uint32_t len = w1 & gem_bits::rx_len_mask;
      if (len == 0 || len > filled.tailroom() || len > gem_rx_buffer_bytes) {
        ++stats_.rx_bad_length;
        spares_[spare_count_++] = std::move(filled);
        continue;
      }
      ++stats_.rx_frames;
      if (fresh.capacity() >= gem_rx_buffer_bytes) {
        filled.set_region(0, len);
        spares_[spare_count_++] = std::move(fresh);
        out = io::completion<std::size_t>{std::size_t{len}, std::move(filled)};
      } else if (len > fresh.tailroom()) {
        ++stats_.rx_too_long;
        spares_[spare_count_++] = std::move(filled);
        out = io::completion<std::size_t>{std::unexpected(io::error::message_too_long),
                                          std::move(fresh)};
      } else {
        ++stats_.rx_copied;
        std::memcpy(fresh.append(len).data(), filled.storage(), len);
        spares_[spare_count_++] = std::move(filled);
        out = io::completion<std::size_t>{std::size_t{len}, std::move(fresh)};
      }
    }
    if (consumed)
      refill();
    return out;
  }

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  gem_config cfg_{};
  std::span<std::byte> mem_{}; // the rings while mapped for the device
  dma_addr mem_dma_{};
  std::byte* rx_ring_ = nullptr;
  std::byte* tx_ring_ = nullptr;
  std::byte* park_ = nullptr; // the priority queues' receive and transmit descriptors
  std::uint16_t rxn_ = 0, txn_ = 0;
  std::uint16_t rx_next_ = 0, rx_tail_ = 0, rx_count_ = 0; // oldest posted / next to post
  std::uint16_t tx_clean_ = 0, tx_tail_ = 0;
  vtr::lease rx_lease_[gem_max_ring];
  vtr::lease tx_lease_[gem_max_ring];
  vtr::lease spares_[gem_max_ring]; // receive buffers waiting to be posted (unmapped)
  std::uint16_t spare_count_ = 0;
  receive_awaiter* waiter_ = nullptr;
  gem_stats stats_{};
  io::mac_address mac_{};
  std::uint32_t queues_ = 0;
  std::uint32_t nwctrl_ = 0, nwcfg_ = 0;
  bool started_ = false; // init quiesced the device: shutdown quiesces it again
  bool ready_ = false;
  bool discarding_ = false;
  bool isr_write_clear_ = false; // the interrupt status clears when written back
};

} // namespace vtr::cadence
