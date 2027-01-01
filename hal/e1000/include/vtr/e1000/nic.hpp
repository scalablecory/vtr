// The Intel gigabit Ethernet controllers' common driver: one receive and one transmit
// descriptor ring, generic over a register bus (regs::bus: BAR0 mapped, or a register
// model), a DMA domain (machine::dma_domain, decision 0039) and a Chip: the register
// layout, descriptor formats and interrupt wiring of one controller. e1000e.hpp (82574L,
// legacy descriptors) and igb.hpp (82576, advanced descriptors) name the chips.
//
// nic_device is an io::packet_device and an io::event_source: poll() reclaims transmitted
// buffers, posts receive buffers and completes the waiting receive. Interrupts (MSI-X
// entries named in nic_config) only need to wake the core; the run loop then polls.
//
// Receive ring: the hardware owns descriptors [RDH, RDT); the driver consumes completed
// ones in order from rx_next_ (behind RDH) and posts buffers at RDT. One descriptor is
// always left unposted (RDT == RDH reads as an empty ring), so a ring of n descriptors
// holds n - 1 buffers. receive(lease) completes with a filled buffer (the frame as its
// active region) and keeps the caller's empty lease to post in its place; a lease too
// small to post (below rx_buffer_bytes) is filled by copying instead. Receive buffers are
// at least 2048 bytes: the device writes up to its buffer size (RCTL.BSIZE or
// SRRCTL.BSIZEPACKET) whatever the frame.
//
// What the device writes back is untrusted: a descriptor is read only where a buffer is
// posted, its length must fit the buffer, a frame without EOP (spread over descriptors,
// which no frame of at most 1522 bytes needs) is dropped with its continuations, and one
// with a receive error (CRC, symbol, sequence, carrier extension, RX data error) is
// dropped. Each is counted; the buffer goes back to the ring.
//
// Transmit ring: one descriptor per frame (a lease is contiguous), with RS, so the device
// writes DD back for each; the driver reclaims completed descriptors in order. A ring of n
// holds n - 1 frames in flight; a full ring fails try_transmit with no_buffer_space.
//
// Lifetime: the driver owns every posted lease until the device completes it, or until
// shutdown(), which resets the device (stopping its DMA) before releasing them.
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): descriptors are stored before the tail
// doorbell after a dma_wmb; a DD bit is read before the rest of the write-back after a
// dma_rmb; and what the CPU read of a completed slot or buffer is read before the slot or
// buffer goes back (a dma_rmb in reclaim and before the receive refill).
#pragma once

#include <bit>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::e1000 {

static_assert(std::endian::native == std::endian::little,
              "descriptors are stored in native order: little-endian CPUs only");

inline constexpr std::uint16_t no_vector = 0xffff;
inline constexpr std::uint16_t max_ring = 256; // descriptors per ring (the lease arrays)
inline constexpr std::uint16_t min_ring = 8;   // RDLEN/TDLEN are multiples of 128 bytes
inline constexpr std::uint32_t desc_bytes = 16;
inline constexpr std::uint32_t ring_align = 128;
// The receive buffer size the device is programmed with, and the capacity a posted lease
// needs: the device may write this many bytes into any receive buffer.
inline constexpr std::uint32_t rx_buffer_bytes = 2048;
// A sent frame is at most the MTU and header, 4 bytes more with a VLAN tag (io::frame_fits),
// without FCS: no jumbo frames. A shorter one than this is sent with zeros behind it: the
// chips need so much to pad a frame to Ethernet's 60 bytes themselves (TCTL.PSP), as
// Linux's e1000e and igb say.
inline constexpr std::uint32_t min_sent_bytes = 17;
inline constexpr std::uint32_t removed_status = 0xffffffff; // STATUS with no device answering
// Bounded register waits. Each read is an MMIO exit under a hypervisor (microseconds), so
// the bounds are seconds; on hardware every one of these completes in microseconds.
inline constexpr std::uint32_t reset_polls = 1'000'000;
inline constexpr std::uint32_t master_disable_polls = 100'000;
inline constexpr std::uint32_t mdic_polls = 100'000;
inline constexpr std::uint32_t queue_enable_polls = 100'000;

// Registers both controllers have at the same offsets (82574L datasheet 10.2, 82576
// datasheet 8.2).
namespace reg {
using regs::access;
struct ctrl : regs::reg<0x0000, std::uint32_t, access::rw> {};
struct status : regs::reg<0x0008, std::uint32_t, access::ro> {};
struct ctrl_ext : regs::reg<0x0018, std::uint32_t, access::rw> {};
struct mdic : regs::reg<0x0020, std::uint32_t, access::rw> {};
struct icr : regs::reg<0x00c0, std::uint32_t, access::w1c> {}; // written to clear (MSI-X)
struct ims : regs::reg<0x00d0, std::uint32_t, access::w1s> {};
struct imc : regs::reg<0x00d8, std::uint32_t, access::wo> {};
struct rctl : regs::reg<0x0100, std::uint32_t, access::rw> {};
struct tctl : regs::reg<0x0400, std::uint32_t, access::rw> {};
struct tipg : regs::reg<0x0410, std::uint32_t, access::rw> {};
struct ral0 : regs::reg<0x5400, std::uint32_t, access::rw> {};
struct rah0 : regs::reg<0x5404, std::uint32_t, access::rw> {};
} // namespace reg

namespace bits {
inline constexpr std::uint32_t ctrl_fd = 1u << 0, ctrl_gio_master_disable = 1u << 2,
                               ctrl_lrst = 1u << 3, ctrl_slu = 1u << 6, ctrl_frcspd = 1u << 11,
                               ctrl_frcdplx = 1u << 12, ctrl_rst = 1u << 26;
inline constexpr std::uint32_t status_lu = 1u << 1, status_gio_master_enable = 1u << 19;
inline constexpr std::uint32_t ctrl_ext_drv_load = 1u << 28;
inline constexpr std::uint32_t mdic_reg_shift = 16, mdic_phy_shift = 21, mdic_op_write = 1u << 26,
                               mdic_op_read = 2u << 26, mdic_ready = 1u << 28,
                               mdic_error = 1u << 30;
inline constexpr std::uint32_t icr_lsc = 1u << 2;
inline constexpr std::uint32_t rctl_en = 1u << 1, rctl_mpe = 1u << 4, rctl_bam = 1u << 15,
                               rctl_secrc = 1u << 26; // BSIZE 00: 2048 bytes
inline constexpr std::uint32_t tctl_en = 1u << 1, tctl_psp = 1u << 3, tctl_ct = 0x0fu << 4,
                               tctl_cold = 0x3fu << 12;
inline constexpr std::uint32_t tipg_copper = 8u | (8u << 10) | (6u << 20);
inline constexpr std::uint32_t rah_av = 1u << 31;
// The internal PHY (MDIC address 1): basic mode control (IEEE 802.3 22.2.4.1).
inline constexpr std::uint32_t phy_address = 1, phy_bmcr = 0;
inline constexpr std::uint16_t bmcr_anrestart = 1u << 9, bmcr_autoen = 1u << 12;
} // namespace bits

struct nic_config {
  std::uint16_t rx_ring = 256; // descriptors: a multiple of 8, from 8 to max_ring
  std::uint16_t tx_ring = 256;
  // MSI-X entry for receive interrupts; no_vector: none (the composition polls).
  std::uint16_t rx_vector = 0;
  // MSI-X entry for link-state changes (the "other" cause); no_vector: none.
  std::uint16_t link_vector = no_vector;

  // Whether both rings have a size that the chips can have. Which vectors there are depends
  // on the chip, so `init` alone checks those.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_possible(rx_ring) && ring_possible(tx_ring);
  }

private:
  static constexpr bool ring_possible(std::uint16_t size) noexcept {
    return size >= min_ring && size <= max_ring && size % 8 == 0;
  }
};

struct nic_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0,
                tx_full = 0, // sends refused: every transmit descriptor in flight
      rx_errors = 0,         // frames the device marked with a receive error
      rx_fragmented = 0,     // frames spread over descriptors (no EOP): dropped
      rx_bad_length = 0,     // write-backs of length 0 or past the buffer
      rx_copied = 0,         // frames copied into a caller lease too small to post
      rx_too_long = 0,       // frames larger than that lease: dropped
      dma_map_failures = 0,  // sends refused and receive buffers held back
      link_changes = 0, master_disable_timeouts = 0, interrupt_rearms = 0,
                removals = 0; // STATUS read all ones at link_changed(): the device is gone
};

enum class init_error : std::uint8_t {
  bad_config,    // a ring size not a multiple of 8 in [8, max_ring], or a vector past the chip's
  no_memory,     // `mem` too small or misaligned, or the domain cannot map it
  reset_timeout, // CTRL.RST never cleared
  no_mac,        // receive address 0 not valid (RAH.AV clear, zero or multicast)
  phy_timeout,   // an MDIC access never completed, or the PHY refused it
  queue_timeout, // a queue enable bit never read back set
  no_buffers,    // the pool could not fill the receive ring
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::bad_config:
    return "a ring's size or an interrupt vector is not one that this card can have";
  case init_error::no_memory:
    return "the memory for the rings is too small, not on a multiple of 128, or out of the "
           "card's reach";
  case init_error::reset_timeout:
    return "the card does not come out of its reset";
  case init_error::no_mac:
    return "the card has no address of its own: was it asked too early, or is its memory empty?";
  case init_error::phy_timeout:
    return "the part of the card that drives the cable does not answer";
  case init_error::queue_timeout:
    return "the card does not start one of its queues";
  case init_error::no_buffers:
    return "there are too few buffers, or they are smaller than 2048 bytes";
  }
  return "unknown error";
}

// What a receive write-back says (Chip::read_rx); the fields are the device's word.
struct rx_writeback {
  bool eop = false;
  bool error = false;
  std::uint16_t length = 0;
};

namespace detail {
inline void store32(std::byte* p, std::uint32_t v) noexcept {
  *reinterpret_cast<volatile std::uint32_t*>(p) = v;
}
inline void store64(std::byte* p, std::uint64_t v) noexcept {
  *reinterpret_cast<volatile std::uint64_t*>(p) = v;
}
inline std::uint32_t load32(const std::byte* p) noexcept {
  return *reinterpret_cast<const volatile std::uint32_t*>(p);
}
inline std::uint16_t load16(const std::byte* p) noexcept {
  return *reinterpret_cast<const volatile std::uint16_t*>(p);
}
inline std::uint8_t load8(const std::byte* p) noexcept {
  return *reinterpret_cast<const volatile std::uint8_t*>(p);
}
} // namespace detail

template <class C, class B>
concept chip = requires(regs::block<B>& r, const nic_config& cfg, std::byte* d, const std::byte* cd,
                        std::uint64_t a, std::uint16_t n) {
  { C::msix_vectors } -> std::convertible_to<std::uint16_t>;
  { C::restart_autoneg } -> std::convertible_to<bool>;
  { C::setup_rx(r, a, n) } -> std::same_as<bool>;
  { C::setup_tx(r, a, n) } -> std::same_as<bool>;
  C::write_rdt(r, n);
  C::write_tdt(r, n);
  C::setup_interrupts(r, cfg);
  C::mask_interrupts(r);
  C::rearm_rx(r);
  C::ack_link(r, cfg);
  C::post_rx(d, a);
  { C::rx_done(cd) } -> std::same_as<bool>;
  { C::read_rx(cd) } -> std::same_as<rx_writeback>;
  C::post_tx(d, a, n);
  { C::tx_done(cd) } -> std::same_as<bool>;
};

// What nic_device asks of its surroundings, when it has only the card: waits that are bounded by
// counts of register reads, and no way to end the card's DMA but the card's own reset. card.hpp
// has the other.
struct counted_waits {
  static constexpr bool ends_dma = false;
  using owner = counted_waits;
  // Whether `done()` became true within `polls` looks.
  template <class Done>
  static bool until(std::uint32_t polls, Done done) noexcept {
    for (std::uint32_t i = 0; i < polls; ++i)
      if (done())
        return true;
    return false;
  }
};

template <regs::bus B, machine::dma_domain Dma, class Chip, class Around = counted_waits>
  requires chip<Chip, B>
class nic_device {
  // The rings are shared with the device for as long as it runs: they need coherent DMA
  // (PCIe devices on x86-64 snoop the caches; decision 0018).
  static_assert(Dma::coherent, "e1000::nic_device needs a cache-coherent DMA domain");

public:
  using chip_type = Chip;
  nic_device() noexcept = default;
  nic_device(const nic_device&) = delete;
  nic_device& operator=(const nic_device&) = delete;
  ~nic_device() { shutdown(); }

  // DMA bytes for both rings (descriptor memory; the buffers are leases).
  static constexpr std::size_t memory_needed(std::uint16_t rx_ring,
                                             std::uint16_t tx_ring) noexcept {
    return (std::size_t{rx_ring} + tx_ring) * desc_bytes;
  }

  // Resets the controller and brings it up (82574L datasheet 4.6, 82576 datasheet 4.5):
  // interrupts masked, bus mastering quiesced, CTRL.RST, the MAC address from receive
  // address 0 (loaded from the NVM by the reset), the link set up, the rings programmed
  // and the receive ring filled from `rx_pool` (rx_ring - 1 buffers of at least
  // rx_buffer_bytes), then the interrupts of `cfg`. `mem`: memory_needed bytes, 128-byte
  // aligned, mapped for the device once (map_static) until shutdown.
  std::expected<void, init_error> init(B bus, Dma& dma, std::span<std::byte> mem,
                                       buffer_pool& rx_pool, const nic_config& cfg) noexcept {
    shutdown();
    failed_ = false;
    if (!cfg.valid() || !valid_vector(cfg.rx_vector) || !valid_vector(cfg.link_vector))
      return std::unexpected(init_error::bad_config);
    if (mem.size() < memory_needed(cfg.rx_ring, cfg.tx_ring) ||
        reinterpret_cast<std::uintptr_t>(mem.data()) % ring_align != 0)
      return std::unexpected(init_error::no_memory);
    r_ = regs::block<B>(bus);
    dma_ = &dma;
    cfg_ = cfg;
    if (!reset_device())
      return std::unexpected(init_error::reset_timeout); // nothing posted yet
    started_ = true;
    if constexpr (Around::ends_dma)
      around_.begin_dma(); // not before: until its reset the card may use the rings that it had
    const std::uint32_t ral = r_.template read<reg::ral0>().raw();
    const std::uint32_t rah = r_.template read<reg::rah0>().raw();
    for (int i = 0; i < 4; ++i)
      mac_.bytes[i] = static_cast<std::uint8_t>(ral >> (8 * i));
    mac_.bytes[4] = static_cast<std::uint8_t>(rah);
    mac_.bytes[5] = static_cast<std::uint8_t>(rah >> 8);
    if (!(rah & bits::rah_av) || mac_ == io::mac_address{} || mac_.is_multicast())
      return fail(init_error::no_mac);

    // Link: set link up, no forced speed (the PHY negotiates), driver loaded.
    const std::uint32_t c = r_.template read<reg::ctrl>().raw();
    r_.template write<reg::ctrl>((c | bits::ctrl_slu) &
                                 ~(bits::ctrl_lrst | bits::ctrl_frcspd | bits::ctrl_frcdplx));
    r_.template write<reg::ctrl_ext>(r_.template read<reg::ctrl_ext>().raw() |
                                     bits::ctrl_ext_drv_load);
    if constexpr (Chip::restart_autoneg)
      if (!restart_autoneg())
        return fail(init_error::phy_timeout);

    // The span mapped is the one kept and later unmapped (unmap_static ends exactly the
    // mapping map_static made), and it is kept before the address is checked, so a
    // translating domain's misaligned mapping is ended by fail() too.
    const auto ring_mem = mem.first(memory_needed(cfg.rx_ring, cfg.tx_ring));
    const auto mapped = dma.map_static(ring_mem);
    if (!mapped)
      return fail(init_error::no_memory);
    mem_ = ring_mem;
    if (mapped->value % ring_align != 0)
      return fail(init_error::no_memory);
    mem_dma_ = *mapped;
    std::memset(mem_.data(), 0, mem_.size());
    barrier::dma_wmb(); // the zeroed rings before the registers that give them to the device
    rx_ring_ = mem_.data();
    tx_ring_ = mem_.data() + std::size_t{cfg.rx_ring} * desc_bytes;
    rxn_ = cfg.rx_ring;
    txn_ = cfg.tx_ring;
    rx_next_ = rx_tail_ = tx_clean_ = tx_tail_ = 0;
    spare_count_ = 0;
    discarding_ = false;

    // Transmit first (nothing in flight), then receive with its buffers posted.
    r_.template write<reg::tipg>(bits::tipg_copper);
    if (!Chip::setup_tx(r_, static_dma(tx_ring_), txn_))
      return fail(init_error::queue_timeout);
    r_.template write<reg::tctl>(bits::tctl_en | bits::tctl_psp | bits::tctl_ct | bits::tctl_cold);
    for (std::uint16_t i = 0; i + 1 < rxn_; ++i) {
      vtr::lease l = rx_pool.try_acquire();
      if (l.empty() || l.capacity() < rx_buffer_bytes)
        return fail(init_error::no_buffers); // `l` goes back to its pool here
      spares_[spare_count_++] = std::move(l);
    }
    if (!Chip::setup_rx(r_, static_dma(rx_ring_), rxn_))
      return fail(init_error::queue_timeout);
    // Multicast promiscuous (mDNS, IPv6 neighbour discovery) and broadcast; the CRC
    // stripped; 2048-byte buffers.
    r_.template write<reg::rctl>(bits::rctl_en | bits::rctl_bam | bits::rctl_mpe |
                                 bits::rctl_secrc);
    ready_ = true;
    refill(); // the buffers the domain refuses wait as spares for a later poll
    Chip::setup_interrupts(r_, cfg_);
    link_up_ = (r_.template read<reg::status>().raw() & bits::status_lu) != 0;
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
  [[nodiscard]] const nic_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint16_t rx_ring_size() const noexcept { return rxn_; }
  [[nodiscard]] std::uint16_t tx_ring_size() const noexcept { return txn_; }
  // Receive buffers posted to the device now (at most rx_ring_size() - 1).
  [[nodiscard]] std::uint16_t rx_posted() const noexcept {
    return ring_count(rx_next_, rx_tail_, rxn_);
  }
  [[nodiscard]] std::uint16_t tx_in_flight() const noexcept {
    return ring_count(tx_clean_, tx_tail_, txn_);
  }
  // The same after a look at what the card has sent since, whose leases are released.
  std::uint16_t look_in_flight() noexcept {
    if (ready_)
      reclaim_tx();
    return tx_in_flight();
  }
  // io::bounded_packet_device.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept {
    return !ready_ || tx_in_flight() + frames < txn_ || look_in_flight() + frames < txn_;
  }
  // Whether init's ring memory is mapped for the device (from init until shutdown).
  [[nodiscard]] bool memory_mapped() const noexcept { return !mem_.empty(); }

  // Link state (STATUS.LU) as of init or the last link_changed().
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // Call on the link interrupt (cfg.link_vector) or periodically: acknowledges the link
  // status change cause (so the next change interrupts again), reads STATUS.LU and
  // returns the new state if it changed since the last call. STATUS reading all ones (a
  // removed device) stops the driver as failed: README, Errors.
  std::optional<bool> link_changed() noexcept {
    if (!ready_)
      return std::nullopt;
    Chip::ack_link(r_, cfg_);
    const std::uint32_t status = r_.template read<reg::status>().raw();
    if (status == removed_status) {
      ++stats_.removals;
      failed_ = true;
      ready_ = false;
    }
    const bool up = ready_ && (status & bits::status_lu) != 0;
    if (up == link_up_)
      return std::nullopt;
    link_up_ = up;
    ++stats_.link_changes;
    return up;
  }

  // Resets the device (its DMA stops), then releases every buffer and the ring memory; a
  // waiting receive throws at the next poll (README, Errors). A device that does not
  // reset may still write the buffers it holds: that is fatal (a panic), never a quiet
  // use after free. A removed device is not reset: it is gone from the bus. One found
  // removed only here fails like one that link_changed() found.
  void shutdown() noexcept {
    if (!started_)
      return;
    if (!failed_)
      stop_device();
    release_all();
  }

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
    return {this, std::move(l), tok};
  }

  // Takes ownership of `l` (one frame) and queues it. no_buffer_space when the ring is full
  // or the domain cannot map the lease, which is released then. Throws: README, Errors.
  io::outcome<void> try_transmit(vtr::lease l) {
    if (!ready_)
      io::raise_packet_failure(stop_code());
    reclaim_tx();
    if (!io::frame_fits(capabilities().mtu, l.bytes()))
      io::raise_packet_failure(io::error::invalid_argument);
    if (l.size() < min_sent_bytes) {
      const std::uint32_t more = min_sent_bytes - l.size();
      if (l.tailroom() < more)
        io::raise_packet_failure(io::error::invalid_argument);
      std::memset(l.append(more).data(), 0, more);
    }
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
    Chip::post_tx(tx_desc(s), mapped->value, static_cast<std::uint16_t>(l.size()));
    tx_lease_[s] = std::move(l);
    tx_tail_ = next(s, txn_);
    barrier::dma_wmb(); // descriptor before the doorbell
    Chip::write_tdt(r_, tx_tail_);
    ++stats_.tx_frames;
    return {};
  }

  // --- event_source ----------------------------------------------------------------------
  bool poll() noexcept {
    bool progress = false;
    if (ready_) {
      progress = reclaim_tx();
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
        r = io::completion<std::size_t>{std::unexpected(stop_code()), std::move(w->l_)};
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
    receive_awaiter(nic_device* d, vtr::lease l, io::cancel_token t) noexcept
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
        // One receive at a time: a second fails at once with its lease, and the first
        // stays the waiter (replacing it would leave it suspended for good).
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
      d_->waiter_ = this; // one receive at a time
      reg_.self = this;
      t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
        // Completed at the next poll(); cancellation callbacks never resume.
        static_cast<hook*>(r)->self->canceled_ = true;
      });
    }
    // Throws: io::raise_packet_failure's kinds for a code that is not a value (README).
    io::completion<std::size_t> await_resume() {
      if (done_ && !canceled_)
        return io::packet_received(std::move(result_));
      return io::packet_received(
          {std::unexpected(canceled_ ? io::error::canceled : d_->stop_code()), std::move(l_)});
    }

  private:
    friend class nic_device;
    friend typename Around::owner;
    struct hook : io::cancel_registration {
      receive_awaiter* self = nullptr;
    };
    nic_device* d_;
    vtr::lease l_;
    io::cancel_token t_;
    hook reg_;
    std::coroutine_handle<> h_{};
    io::completion<std::size_t> result_{std::unexpected(io::error::closed), {}};
    bool done_ = false;
    bool canceled_ = false;
  };

private:
  friend typename Around::owner;
  static constexpr bool valid_vector(std::uint16_t v) noexcept {
    return v == no_vector || v < Chip::msix_vectors;
  }
  static constexpr std::uint16_t next(std::uint16_t i, std::uint16_t n) noexcept {
    return static_cast<std::uint16_t>(i + 1 == n ? 0 : i + 1);
  }
  static constexpr std::uint16_t ring_count(std::uint16_t from, std::uint16_t to,
                                            std::uint16_t n) noexcept {
    return n == 0 ? 0 : static_cast<std::uint16_t>(to >= from ? to - from : n - from + to);
  }
  std::byte* rx_desc(std::uint16_t i) const noexcept {
    return rx_ring_ + std::size_t{i} * desc_bytes;
  }
  std::byte* tx_desc(std::uint16_t i) const noexcept {
    return tx_ring_ + std::size_t{i} * desc_bytes;
  }
  [[nodiscard]] std::uint64_t static_dma(const std::byte* p) const noexcept {
    return mem_dma_.value + static_cast<std::uint64_t>(p - mem_.data());
  }

  // Interrupts masked, bus mastering stopped (bounded: a timeout is counted and the reset
  // goes ahead, as it also stops the device), CTRL.RST, and a bounded wait for it to
  // clear; interrupts masked again (the reset restores the defaults). False if RST stays.
  bool reset_device() noexcept {
    Chip::mask_interrupts(r_);
    r_.template write<reg::rctl>(0);
    r_.template write<reg::tctl>(0);
    r_.template write<reg::ctrl>(r_.template read<reg::ctrl>().raw() |
                                 bits::ctrl_gio_master_disable);
    if (!around_.until(master_disable_polls, [this]() noexcept {
          return !(r_.template read<reg::status>().raw() & bits::status_gio_master_enable);
        }))
      ++stats_.master_disable_timeouts;
    r_.template write<reg::ctrl>(r_.template read<reg::ctrl>().raw() | bits::ctrl_rst);
    if (!around_.until(reset_polls, [this]() noexcept {
          return !(r_.template read<reg::ctrl>().raw() & bits::ctrl_rst);
        }))
      return false;
    Chip::mask_interrupts(r_);
    return true;
  }

  // One MDIC access to the internal PHY, bounded; nullopt on timeout or a PHY error.
  std::optional<std::uint16_t> mdic(std::uint32_t op, std::uint32_t phy_reg,
                                    std::uint16_t data) noexcept {
    r_.template write<reg::mdic>(op | (phy_reg << bits::mdic_reg_shift) |
                                 (bits::phy_address << bits::mdic_phy_shift) | data);
    std::uint32_t answer = 0;
    if (!around_.until(mdic_polls,
                       [&]() noexcept {
                         answer = r_.template read<reg::mdic>().raw();
                         return (answer & bits::mdic_ready) != 0;
                       }) ||
        (answer & bits::mdic_error) != 0)
      return std::nullopt;
    return static_cast<std::uint16_t>(answer);
  }
  // Auto-negotiation enabled and restarted on the PHY (IEEE 802.3 22.2.4.1.4): a reset of
  // the 82576 leaves the link down until the PHY negotiates again.
  bool restart_autoneg() noexcept {
    const auto bmcr = mdic(bits::mdic_op_read, bits::phy_bmcr, 0);
    if (!bmcr)
      return false;
    return mdic(bits::mdic_op_write, bits::phy_bmcr,
                static_cast<std::uint16_t>(*bmcr | bits::bmcr_autoen | bits::bmcr_anrestart))
        .has_value();
  }

  std::unexpected<init_error> fail(init_error e) noexcept {
    stop_device();
    release_all();
    return std::unexpected(e);
  }
  // Ends the device's DMA: it is reset, or gone from the bus (every register reads all
  // ones, the reset bit too). A device still there that does not reset is fatal.
  void stop_device() noexcept {
    const auto gone = [this]() noexcept {
      return r_.template read<reg::status>().raw() == removed_status;
    };
    if (!gone()) { // else its waits would run to their ends
      if (reset_device())
        return;
      if constexpr (Around::ends_dma) {
        around_.end_dma();
        if (!gone())
          return;
      } else if (!gone()) {
        panic("e1000: the controller did not reset; its buffers cannot be released");
      }
    }
    ++stats_.removals;
    failed_ = true;
  }
  // Every lease back to its pool (their mappings ended), then the ring memory. Only after
  // the device was reset.
  void release_all() noexcept {
    for (std::uint16_t s = 0; s < max_ring; ++s) {
      release(rx_lease_[s], machine::dma_direction::from_device);
      release(tx_lease_[s], machine::dma_direction::to_device);
      spares_[s].reset(); // never mapped
    }
    spare_count_ = 0;
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    ready_ = false;
    link_up_ = false;
    started_ = false;
    rxn_ = txn_ = 0;
    rx_next_ = rx_tail_ = tx_clean_ = tx_tail_ = 0;
  }
  void release(vtr::lease& l, machine::dma_direction dir) noexcept {
    if (l.empty())
      return;
    dma_->unmap(l, dir);
    l.reset();
  }

  // Posts spares at RDT while the ring has room (one descriptor stays unposted); a lease
  // the domain refuses stays a spare for the next poll (one attempt per poll, never a
  // loop). Writes RDT once if anything was posted.
  bool refill() noexcept {
    bool posted = false;
    barrier::dma_rmb(); // the write-backs and buffers read before, before any slot goes back
    while (spare_count_ > 0 && next(rx_tail_, rxn_) != rx_next_) {
      vtr::lease& l = spares_[spare_count_ - 1];
      l.clear();
      const auto mapped = dma_->map(l, machine::dma_direction::from_device);
      if (!mapped) {
        ++stats_.dma_map_failures;
        break;
      }
      Chip::post_rx(rx_desc(rx_tail_), mapped->value);
      rx_lease_[rx_tail_] = std::move(l);
      --spare_count_;
      rx_tail_ = next(rx_tail_, rxn_);
      posted = true;
    }
    if (posted) {
      barrier::dma_wmb(); // descriptors before the doorbell
      Chip::write_rdt(r_, rx_tail_);
    }
    return posted;
  }
  bool reclaim_tx() noexcept {
    bool any = false;
    while (tx_clean_ != tx_tail_ && Chip::tx_done(tx_desc(tx_clean_))) {
      barrier::dma_rmb(); // done with the buffer before it is handed on
      release(tx_lease_[tx_clean_], machine::dma_direction::to_device);
      tx_clean_ = next(tx_clean_, txn_);
      any = true;
    }
    return any;
  }
  // A posted descriptor at rx_next_ the device has completed. Descriptors past the posted
  // ones are never read: a write-back there is not the device's to make.
  [[nodiscard]] bool rx_available() const noexcept {
    return ready_ && rx_next_ != rx_tail_ && Chip::rx_done(rx_desc(rx_next_));
  }
  // Consumes completed descriptors until one holds a frame to deliver, which completes
  // with `fresh` posted (or filled by copying); dropped write-backs put their buffers
  // back. nullopt, `fresh` untouched, if none was deliverable.
  std::optional<io::completion<std::size_t>> take_rx(vtr::lease& fresh) noexcept {
    std::optional<io::completion<std::size_t>> out;
    bool consumed = false;
    while (!out && rx_available()) {
      barrier::dma_rmb(); // DD before the other fields
      const std::uint16_t s = rx_next_;
      const rx_writeback wb = Chip::read_rx(rx_desc(s));
      vtr::lease filled = std::move(rx_lease_[s]);
      dma_->unmap(filled, machine::dma_direction::from_device);
      rx_next_ = next(s, rxn_);
      consumed = true;
      if (discarding_ || !wb.eop) { // a frame spread over descriptors: dropped whole
        if (!discarding_)
          ++stats_.rx_fragmented;
        discarding_ = !wb.eop;
        spares_[spare_count_++] = std::move(filled);
        continue;
      }
      if (wb.error || wb.length == 0 || wb.length > filled.tailroom() ||
          wb.length > rx_buffer_bytes) {
        ++(wb.error ? stats_.rx_errors : stats_.rx_bad_length);
        spares_[spare_count_++] = std::move(filled);
        continue;
      }
      const std::uint32_t len = wb.length;
      ++stats_.rx_frames;
      if (fresh.capacity() >= rx_buffer_bytes) {
        filled.set_region(0, len);
        spares_[spare_count_++] = std::move(fresh);
        out = io::completion<std::size_t>{std::size_t{len}, std::move(filled)};
      } else if (len > fresh.tailroom()) {
        // Too small to post and too small for the frame: dropped and reported, never cut.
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
    if (consumed) {
      refill();
      if (cfg_.rx_vector != no_vector) {
        Chip::rearm_rx(r_);
        ++stats_.interrupt_rearms;
      }
    }
    return out;
  }

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  nic_config cfg_{};
  std::span<std::byte> mem_{}; // the rings while mapped for the device
  dma_addr mem_dma_{};
  std::byte* rx_ring_ = nullptr;
  std::byte* tx_ring_ = nullptr;
  std::uint16_t rxn_ = 0, txn_ = 0;
  std::uint16_t rx_next_ = 0, rx_tail_ = 0;  // consumed up to / posted up to (RDT)
  std::uint16_t tx_clean_ = 0, tx_tail_ = 0; // reclaimed up to / queued up to (TDT)
  vtr::lease rx_lease_[max_ring];
  vtr::lease tx_lease_[max_ring];
  vtr::lease spares_[max_ring]; // receive buffers waiting to be posted (unmapped)
  std::uint16_t spare_count_ = 0;
  receive_awaiter* waiter_ = nullptr;
  nic_stats stats_{};
  io::mac_address mac_{};
  bool started_ = false; // the device was reset by init: shutdown resets it again
  bool ready_ = false;
  bool failed_ = false;     // removed (link_changed saw it) until the next init; ready_ false
  bool discarding_ = false; // inside a frame without EOP: drop through its last descriptor
  bool link_up_ = false;
  [[no_unique_address]] Around around_{};

  // Not ready: io_failure once removed, else closed (shut down, not started).
  [[nodiscard]] io::error stop_code() const noexcept {
    return failed_ ? io::error::io_failure : io::error::closed;
  }
};

} // namespace vtr::e1000
