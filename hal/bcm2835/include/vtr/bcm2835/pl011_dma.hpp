// The PL011's bytes moved by two channels of the BCM2835 DMA engine: a device for
// arm::pl011::port (`vtr/arm/pl011_stream.hpp`), whose byte stream, BREAK and cancellation
// stay as they are. Written from Arm DDI 0183 (DMACR and the FIFO's requests, 2.4.3) and
// the BCM2835 ARM Peripherals manual, chapter 4.
//
//   pl011_dma_port<B, D, C>   the port: built with std::in_place, a clock, then the
//                             arguments of pl011_dma's constructor
//   pl011_dma<B, D, C>        the device: channels, ring and staging words
//
// The engine moves whole 32-bit words, so a character takes a word of memory each way: a
// received one is DR as read, its error flags with it.
//
// Receive. One control block that names itself as the next writes DR's words round a ring.
// Its progress is read from the ring: a word not yet written holds a value DR cannot
// (rx_unwritten), which the driver puts back a whole cache line at a time once it has read
// the line. No interrupt says that a character arrived, so while they do poll() is due every
// `poll_every`. When the line has been quiet the receive requests are switched off and the
// UART's own receive interrupts on: nothing is polled until the next character.
// - A ring that fills before poll() runs loses what is in it: one overrun, and the ring starts
//   afresh. service_slack() is how late poll() may be.
// - When the port has no room, the requests are switched off and characters wait in the
//   UART's FIFO, as they do without DMA.
//
// Transmit. send() copies what the port's ring has into the staging words and starts a
// one-shot transfer. With `Interrupts` it has TI.INTEN, and the channel's line rises at its
// end. Without, and as the bound for a lost interrupt, poll() is due when the characters
// should have gone and every `poll_every` after that. A transmitter held by flow control is
// waited for, as without DMA; stop() ends the wait.
//
// The composition polls the port when the UART's line fires, when the transmit channel's
// does (with `Interrupts`), on a kick and at next_due(), and re-arms the lines afterwards.
//
// What is owned, and until when:
//   the ring, the staging words   leases, from the constructor to the destructor. The engine
//                                 writes the ring from open() to close().
//   the two channels              claimed by the constructor.
// close() (the port's stop()), an engine error and a ring that filled stop a channel, which waits a
// bounded time for the writes it launched (dma_engine.hpp). An engine error loses what its channel
// held, the ring's unread characters or one transmission (`faults`). If the writes do not land the
// channel is wedged: it stays paused and its memory is not touched. While the port is open, poll()
// looks again every pl011_wedged_recheck, and it goes on once they have landed; closed, nothing is
// due (next_due() is instant::max()), and the next open() or the destructor looks. Destroying a
// wedged device waits no longer: it leaks the lease of the channel's memory, never calling its release, so what the lease
// came from must live as long as the program. A paused channel fetches no control block, and a new
// device on it is refused (`stuck`) until its writes have landed.
//
// Context: one core, not interrupt-safe.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/bcm2835/dma_engine.hpp>
#include <vtr/bcm2835/error.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

// How often a wedged channel's outstanding writes are looked at again.
inline constexpr time::duration pl011_wedged_recheck = time::milliseconds(1);

// The device's configuration; copied in.
struct pl011_dma_config {
  unsigned tx_channel = 0, rx_channel = 0; // two different ones of the mask
  std::uint32_t channel_mask = 0;          // required: brcm,dma-channel-mask (bit n: channel n)
  dma_addr data{0x7e201000};               // UART0's DR as the engine addresses it
  std::uint8_t tx_dreq = 12, rx_dreq = 14; // UART0's requests (the manual, 4.2.1.3)
  std::uint8_t rx_priority = 8;            // 0 to 15; the transmit channel has 0
  time::duration poll_every = time::milliseconds(1); // while characters arrive

  // Two channels the engine has, requests and a priority its fields hold, and a positive
  // poll_every. The constructor refuses the rest; the mask is its to check too.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return tx_channel != rx_channel && tx_channel < dma_legacy_channels &&
           rx_channel < dma_legacy_channels && tx_dreq < 32 && rx_dreq < 32 && rx_priority < 16 &&
           poll_every > time::duration::zero();
  }
};

// What the device counted since it was built.
struct pl011_dma_stats {
  std::uint64_t laps = 0;         // the receive ring filled: its characters were lost
  std::uint64_t faults = 0;       // the engine reported an error
  std::uint64_t stuck_writes = 0; // a stopped channel's writes did not land in time
  std::uint64_t wakes = 0;        // receptions begun after a quiet line
};

// The device arm::pl011::port drives, on the two channels it owns.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts = false>
class pl011_dma {
public:
  // `uart` and `dma` are the two blocks' registers. `ring` and `staging` are cache-line
  // aligned, whole lines and at least two of them: 4 bytes a character, less one line of
  // `staging` for the control blocks. `domain` and `clock` outlive the device. The UART is
  // not touched until open().
  // Throws: invalid_argument (`bad_config`) for a config that is not valid(), or memory
  // that is not as above or that the engine cannot reach;
  // state_conflict (`in_use`) for a channel that is not the ARM's; io_failure (`stuck`)
  // when a channel's earlier writes are still outstanding. The leases are then released.
  pl011_dma(B uart, B dma, Domain& domain, Clock& clock, vtr::lease ring, vtr::lease staging,
            const pl011_dma_config& config);
  pl011_dma(const pl011_dma&) = delete;
  pl011_dma& operator=(const pl011_dma&) = delete;
  ~pl011_dma();

  // --- what arm::pl011::port calls: the contracts are arm::pl011::uart's -------------------
  bool open(std::uint64_t clock_hz, std::uint32_t baud, bool loopback = false) noexcept;
  void close() noexcept;
  template <class In, class Out>
  arm::pl011::events service(In& in, Out& out) noexcept;
  // The bytes taken into the staging words: 0 while a transfer runs.
  template <class Out>
  unsigned send(Out& out) noexcept;
  void room_again() noexcept;
  [[nodiscard]] bool drained() noexcept;
  void set_break(bool on) noexcept { uart_.set_break(on); }
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation ----------------------------------------------------------------------------
  // How long after next_due() poll() may run while characters arrive back to back, at the
  // rate open() was given. Negative: the ring is too small for `poll_every`.
  [[nodiscard]] time::duration service_slack() const noexcept {
    return time::nanoseconds(static_cast<std::int64_t>(ring_words_.size() - 2 * line_words) *
                             char_ns_) -
           config_.poll_every;
  }
  // Whether the engine may still write a stopped channel's memory.
  [[nodiscard]] bool wedged() const noexcept { return tx_wedged_ || rx_wedged_; }
  [[nodiscard]] const pl011_dma_stats& stats() const noexcept { return stats_; }

private:
  static constexpr std::size_t line_words = dma_line_bytes / 4;
  static constexpr std::uint32_t rx_unwritten = 0xffff'ffffu;
  using direction = machine::dma_direction;
  using line = std::span<std::uint32_t>;

  static bool usable(const vtr::lease& memory) noexcept;
  static vtr::lease borrow(line part) noexcept {
    return vtr::lease::borrow(std::as_writable_bytes(part));
  }
  void give(line part, direction way) noexcept { (void)domain_->map(borrow(part), way); }
  void take(line part, direction way) noexcept { domain_->unmap(borrow(part), way); }
  [[nodiscard]] line ring_line(std::size_t index) noexcept {
    return ring_words_.subspan(index * line_words, line_words);
  }
  void write_block(unsigned index, const dma_cb& block) noexcept;
  void request(std::uint32_t bits) noexcept {
    regs_.template write<arm::pl011::dmacr>(requests_ = bits);
  }

  // Receive.
  void start_ring() noexcept;
  void restart_ring() noexcept;
  bool ring_ready(time::instant now) noexcept;
  [[nodiscard]] bool lapped() noexcept;
  template <class In>
  unsigned scan(In& in, arm::pl011::events& seen) noexcept;
  void pace(bool took, time::instant now) noexcept;
  void sleep() noexcept;

  // Transmit.
  void finish_tx() noexcept;

  arm::pl011::uart<B> uart_;
  regs::block<B> regs_;
  Domain* domain_;
  Clock* clock_;
  pl011_dma_config config_;
  vtr::lease ring_, staging_;
  // The leases' memory as words. The staging's first line holds the control blocks:
  // transmit's, then receive's.
  line ring_words_, blocks_, tx_words_;
  std::uint32_t ring_bus_ = 0, staging_bus_ = 0;
  dma_engine<B> tx_, rx_;

  std::int64_t char_ns_ = 86'806; // 115200 baud
  std::uint32_t requests_ = 0;    // DMACR as written
  bool open_ = false;

  // Receive: awake while the engine takes the characters, asleep while the UART's receive
  // interrupts wait for one. full_: neither, until room_again().
  std::size_t read_ = 0; // the ring's next word to read
  bool awake_ = false, full_ = false, rx_wedged_ = false;
  bool settling_ = false; // just gone to sleep: a last word may still land
  time::instant heard_{}; // when a character was last found
  time::instant rx_due_ = time::instant::max();

  // Transmit: tx_count_ words are with the engine; 0 when it is idle.
  std::size_t tx_count_ = 0;
  bool tx_wedged_ = false;
  time::instant tx_due_ = time::instant::max();

  pl011_dma_stats stats_{};
};

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts = false,
          std::size_t RxBytes = 512, std::size_t TxBytes = 512>
using pl011_dma_port =
    arm::pl011::port<B, time::clock_ref, RxBytes, TxBytes, pl011_dma<B, Domain, Clock, Interrupts>>;

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/pl011_dma_impl.hpp> // IWYU pragma: export
