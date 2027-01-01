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
// writing it back on a GEM built with a clear-on-write status) and a poll. exec::on_line
// does both; a poll alone leaves the line held.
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
// Transmission starts with the network control register's start bit after every frame queued; one
// written while the transmitter is busy is ignored on silicon (UG1085), so poll() writes it again
// when the oldest frame is not done and the transmitter is idle, and next_deadline() has the loop
// look for that, since no interrupt tells of it. A transmit error (retry limit, an AXI error or
// response, an underrun) stops the transmitter with its queue pointer at the ring's base: poll()
// disables transmit, drops the frames queued (counted), resets the ring and enables it again; one
// that does not stop fails the device. What throws: README, Errors.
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
// doorbell are ordered with outer-shareable barriers (vtr/barrier/dma.hpp, decision 0095).
//
// The member functions' bodies are in detail/gem_impl.hpp, included at the end.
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
#include <vtr/cadence/gem_regs.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/phy/mdio.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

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
inline constexpr unsigned gem_max_queues = 8; // queue 0 and priority queues 1 to 7
// Bounded register waits (reads). Each is an MMIO exit under QEMU; on silicon an MDIO frame
// takes about 26 us at 2.5 MHz and a maximal frame about 12 us at 1 Gb/s.
inline constexpr std::uint32_t gem_mdio_polls = 100'000;
inline constexpr std::uint32_t gem_tx_stop_polls = 100'000;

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

  // Whether both rings have a size that the controller can have, and the clock a divider;
  // `init` answers bad_config otherwise.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_possible(rx_ring) && ring_possible(tx_ring) &&
           (pclk_hz == 0 || gem_mdc_divider(pclk_hz) >= 0);
  }

private:
  static constexpr bool ring_possible(std::uint16_t size) noexcept {
    return size >= gem_min_ring && size <= gem_max_ring;
  }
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
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(gem_init_error why) noexcept {
  switch (why) {
  case gem_init_error::bad_config:
    return "a ring's size or the clock is not one that this controller can have";
  case gem_init_error::no_memory:
    return "the memory for the rings is too small, not on a multiple of 64, or out of the "
           "controller's reach";
  case gem_init_error::not_gem:
    return "no network controller of this kind is at this address, or an older one";
  case gem_init_error::unsupported:
    return "a variant of the network controller that the driver does not know";
  case gem_init_error::no_mac:
    return "the network controller has no address: the program has to give one";
  case gem_init_error::no_buffers:
    return "there are too few buffers, or they are smaller than 2048 bytes";
  }
  return "unknown error";
}

namespace detail {
inline void store32(std::byte* p, std::uint32_t v) noexcept {
  *reinterpret_cast<volatile std::uint32_t*>(p) = v;
}
inline std::uint32_t load32(const std::byte* p) noexcept {
  return *reinterpret_cast<const volatile std::uint32_t*>(p);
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

  std::expected<std::uint16_t, phy::mdio_error> read(std::uint8_t phy, std::uint8_t reg) noexcept;
  std::expected<void, phy::mdio_error> write(std::uint8_t phy, std::uint8_t reg,
                                             std::uint16_t v) noexcept;
  std::expected<std::uint16_t, phy::mdio_error> read45(std::uint8_t port, std::uint8_t devad,
                                                       std::uint16_t reg) noexcept;
  std::expected<void, phy::mdio_error> write45(std::uint8_t port, std::uint8_t devad,
                                               std::uint16_t reg, std::uint16_t v) noexcept;

private:
  static constexpr std::uint32_t field(std::uint8_t a, std::uint8_t r) noexcept {
    return (std::uint32_t{a} << gem_bits::mntnc_phy_shift) |
           (std::uint32_t{r} << gem_bits::mntnc_reg_shift) | gem_bits::mntnc_must;
  }
  static std::expected<void, phy::mdio_error>
  done(std::expected<std::uint16_t, phy::mdio_error> r) noexcept;
  bool idle() noexcept;
  std::expected<std::uint16_t, phy::mdio_error> frame(std::uint32_t v) noexcept;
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
  // the device once (map_static) until shutdown, within one 4 GiB window. `clock`: the loop's, for
  // next_deadline().
  std::expected<void, gem_init_error> init(B bus, Dma& dma, std::span<std::byte> mem,
                                           buffer_pool& rx_pool, time::clock_ref clock,
                                           const gem_config& cfg) noexcept;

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
  // io::bounded_packet_device. Its look may reset the transmitter, as a send's does.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept {
    if (!ready_ || tx_in_flight() + frames < txn_)
      return true;
    settle_tx();
    return failed_ || tx_in_flight() + frames < txn_;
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
  bool set_link(const phy::link_status& s) noexcept;
  [[nodiscard]] std::uint32_t network_config() const noexcept { return nwcfg_; }

  // The interrupt line's handler: reads queue 0's interrupt status and clears it (the
  // read does on a GEM built read-to-clear, QEMU's; on one built clear-on-write, design
  // configuration 1 bit 23 clear, the causes read are written back), so the line drops,
  // and counts the causes; the work is poll()'s. Returns the causes.
  std::uint32_t acknowledge() noexcept;

  // Disables the receiver and transmitter (waiting, bounded, for a frame being sent),
  // then releases every buffer and the ring memory; a waiting receive throws at the next poll.
  void shutdown() noexcept;

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
    return {this, std::move(l), tok};
  }

  // Takes ownership of `l` (one frame) and queues it; no_buffer_space when the ring is full
  // or the domain cannot map the lease, released then. Throws: README, Errors.
  io::outcome<void> try_transmit(vtr::lease l);

  // --- event_source ----------------------------------------------------------------------
  bool poll() noexcept;
  // When poll() is to look though no interrupt came: each tx_look while frames are queued. A start
  // written while the transmitter stops is lost, and that it has stopped interrupts nobody.
  static constexpr time::duration tx_look = time::microseconds(250);
  [[nodiscard]] time::instant next_deadline() const noexcept {
    return ready_ && tx_clean_ != tx_tail_ ? clock_->now() + tx_look : time::instant::max();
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
    bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<std::size_t> await_resume(); // throws: io::raise_packet_failure's kinds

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
  void quiesce() noexcept;
  // Waits, bounded, for the transmitter to finish the frame it is sending once transmit
  // is disabled; a timeout is counted. Returns whether it stopped.
  bool wait_tx_stopped() noexcept;

  // Frames are queued and the oldest is not done: the transmitter is still sending, has
  // gone idle with the start lost, or stopped on an error. One status read decides.
  // Returns whether the ring was reset (buffers went back); a start written again is not
  // progress (the device may not have moved yet: no spin on it).
  bool check_tx() noexcept;
  // After a transmit error: the device's queue pointer is back at the ring's base (or
  // anywhere: it is not trusted). Transmit off (the frame in progress waited for), every
  // queued frame dropped (one the device completed is reclaimed as usual), the ring all
  // driver-owned again and its base rewritten, the status cleared, transmit on. One that
  // does not stop fails the device: its ring cannot be rewritten under it.
  void reset_tx() noexcept;

  std::unexpected<gem_init_error> fail(gem_init_error e) noexcept;
  void release_all() noexcept;
  void release(vtr::lease& l, machine::dma_direction dir) noexcept;

  // Posts spares at rx_tail_ while the ring has room; a lease the domain refuses stays a
  // spare for the next poll (one attempt per poll, never a loop); one the GEM cannot
  // address (not 8-byte aligned: the low bits of the word are flags) goes back to its
  // pool. Then, if the device has stopped (receive status "buffer not available": it read
  // a descriptor it did not own, which can only be the first one posted here or the one
  // before it), receive is enabled again so it reads it. The check comes after the posts:
  // the device runs while they are made and may stop at the first one just before it is
  // written (P13BG-1); a check made before posting would miss that stop for good.
  bool refill() noexcept;
  // Gives back the frames the device is done with; whether there were any.
  bool reclaim_tx() noexcept;
  // reclaim_tx(), and when a frame came back with an error bit, the reset an error in the
  // transmit status asks for: with nothing left on the ring check_tx() is not asked, and the
  // old error would drop the next frame. The device may have failed after it.
  bool settle_tx() noexcept;
  // A posted descriptor at rx_next_ the device has completed. Descriptors not posted are
  // never read: a write-back there is not the device's to make.
  [[nodiscard]] bool rx_available() const noexcept {
    return ready_ && rx_count_ != 0 && (detail::load32(rx_desc(rx_next_)) & gem_bits::rx_used);
  }
  // Consumes completed descriptors until one holds a frame to deliver, which completes
  // with `fresh` posted (or filled by copying); dropped write-backs put their buffers
  // back. nullopt, `fresh` untouched, if none was deliverable.
  std::optional<io::completion<std::size_t>> take_rx(vtr::lease& fresh) noexcept;

  regs::block<B> r_{};
  Dma* dma_ = nullptr;
  // init()'s, and read only after it. Optional so that a device in static memory is constant.
  std::optional<time::clock_ref> clock_{};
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
  bool failed_ = false; // the transmitter did not stop (reset_tx) until the next init
  bool discarding_ = false;
  bool tx_error_seen_ = false;   // reclaim_tx() met an error bit: for settle_tx()
  bool isr_write_clear_ = false; // the interrupt status clears when written back
  // Not ready: io_failure once failed, else closed (shut down, not started).
  io::error stop_code() const noexcept {
    return failed_ ? io::error::io_failure : io::error::closed;
  }
};

} // namespace vtr::cadence

#include <vtr/cadence/detail/gem_impl.hpp> // IWYU pragma: export
