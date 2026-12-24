// The BCM2835 auxiliary SPI masters (`brcm,bcm2835-aux-spi`: SPI1 at 0x7e215080, SPI2 at
// 0x7e2150c0, enabled by AUX_ENABLES bits 1 and 2 at 0x7e215004), the no-OS
// implementation of decision 0088's SPI controller. Written from the BCM2835 ARM
// Peripherals manual, 2.3, and its errata (the STAT layout below is the corrected one;
// Linux's spi-bcm2835aux agrees with it):
//   CNTL0   0x00  SPEED 31:20, CS 19:17 (the pattern on CE2..CE0 while asserted),
//                 POSTINPUT 16, VAR_CS 15, VAR_WIDTH 14, DOUTHOLD 13:12, ENABLE 11,
//                 IN_RISING 10, CLEARFIFO 9, OUT_RISING 8, CPOL 7, MSBF_OUT 6, SHIFTLEN 5:0
//   CNTL1   0x04  CSHIGH 10:8, TXEMPTY irq 7, IDLE irq 6, MSBF_IN 1, KEEP_IN 0
//   STAT    0x08  TX_LVL 31:24, RX_LVL 23:16, TX_FULL 10, TX_EMPTY 9, RX_FULL 8,
//                 RX_EMPTY 7, BUSY 6, BITCOUNT 5:0
//   IO      0x20  an entry that releases the chip select when it has shifted
//   TXHOLD  0x30  an entry that keeps it asserted
// SCLK = core clock / (2 * (SPEED + 1)). Each FIFO entry (4 deep each way) is one word: in
// variable-width mode its bit count is in bits 28:24 and its bits are MSB-aligned at bit 23
// (so up to 24 bits a word); what comes in reads back right-aligned.
//
// A transaction, polled from poll(): CNTL1 (MSBF_IN), CNTL0 with CLEARFIFO, then CNTL0 with
// the speed, the chip select's pattern, the mode, VAR_WIDTH, MSBF_OUT and ENABLE; every
// word but the last through TXHOLD and the last through IO, so the chip select stays
// asserted from the first bit to the last; at most four entries unanswered (the manual
// does not say the block waits when its receive FIFO is full, and four queued behind one
// shifting would overrun it if poll() ran late); done when every word came back and BUSY
// is clear. A word left in the receive FIFO then is fault; no progress by the bound (twice
// the bus time plus a slack) is timeout (the FIFOs cleared, the block disabled).
//
// Interrupts (the last template argument, off by default): while poll() waits for the bus,
// CNTL1 has the TXEMPTY interrupt on with words still to send, or the IDLE one once all
// are queued: one at a time, since both are levels and an empty transmit FIFO stays empty
// when nothing is left for it. Ending the transaction turns both off. The two masters and
// the mini UART share one line: poll every driver on it when it fires, re-arm it
// afterwards, and disable it before destroying the last of them. The bound stays: with
// its interrupts lost, a transfer that the FIFO holds completes there, and a longer one is
// timeout.
//
// The block shifts MSB first only; it has modes 0 and 2 (CPOL, data out on one edge and in
// on the other; no CPHA), active-low chip selects 0 to 2, full duplex, words of 1 to 24
// bits. Its chip select leads the first clock edge by a whole bit time and trails the last by
// half of one (the manual, 2.3.1), so a cs_setup_ns above a clock and a cs_hold_ns above half
// a clock are unsupported; cs_idle_ns is kept by the driver.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace aux_spi_regs {
inline constexpr std::uint32_t enables = 0x04; // in the AUX block
inline constexpr std::uint32_t cntl0 = 0x00, cntl1 = 0x04, stat = 0x08, peek = 0x0c, io = 0x20,
                               txhold = 0x30;
inline constexpr unsigned speed_shift = 20, cs_shift = 17;
inline constexpr std::uint32_t cntl0_var_cs = 1u << 15, cntl0_var_width = 1u << 14,
                               cntl0_enable = 1u << 11, cntl0_in_rising = 1u << 10,
                               cntl0_clearfifo = 1u << 9, cntl0_out_rising = 1u << 8,
                               cntl0_cpol = 1u << 7, cntl0_msbf_out = 1u << 6;
inline constexpr std::uint32_t cntl1_txempty_irq = 1u << 7, cntl1_idle_irq = 1u << 6,
                               cntl1_msbf_in = 1u << 1, cntl1_keep_in = 1u;
inline constexpr std::uint32_t stat_tx_full = 1u << 10, stat_tx_empty = 1u << 9,
                               stat_rx_full = 1u << 8, stat_rx_empty = 1u << 7, stat_busy = 1u << 6;
inline constexpr unsigned width_shift = 24;
} // namespace aux_spi_regs

inline constexpr std::uint32_t aux_spi_chip_selects = 3;
inline constexpr std::uint32_t aux_spi_fifo = 4;
inline constexpr std::uint32_t aux_spi_max_speed = 0xfff;
inline constexpr std::uint8_t aux_spi_max_word = 24;

// SPEED for a device whose highest rate is max_hz: the smallest with
// core / (2 * (SPEED + 1)) <= max_hz, or -1 when 4095 is too fast.
constexpr std::int32_t aux_spi_speed(std::uint32_t core_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0)
    return -1;
  const std::uint64_t d = (std::uint64_t{core_hz} + 2ull * max_hz - 1) / (2ull * max_hz);
  const std::uint64_t s = d == 0 ? 0 : d - 1;
  return s > aux_spi_max_speed ? -1 : static_cast<std::int32_t>(s);
}

struct aux_spi_config {
  unsigned which = 1;                           // SPI1 or SPI2
  std::uint32_t core_hz = 0;                    // required: the core clock feeding AUX
  time::duration slack = time::milliseconds(2); // added to each transaction's bound
};

namespace detail {
struct aux_spi_params {
  spi::device_config config{};
  std::uint32_t speed = 0;
  spi::message msg{};
};
struct aux_spi_payload {
  aux_spi_params p{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

template <regs::bus Aux, regs::bus B, time::clock Clock, std::size_t Depth = 8,
          bool Interrupts = false>
class aux_spi {
  using queue_type = io::op_queue<detail::aux_spi_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  struct transfer_ops {
    using backend_type = aux_spi;
    using table_type = typename queue_type::table_type;
    using params_type = detail::aux_spi_params;
    using result_type = spi::completion;
    static table_type& table(aux_spi& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(aux_spi& c, slot& s, const params_type& p) noexcept {
      return c.submit(s, p);
    }
    static void cancel(aux_spi&, slot& s) noexcept { s.payload.cancel = true; }
    static result_type finish(aux_spi&, slot& s) noexcept {
      spi::result<void> st{};
      if (0 > s.result)
        st = std::unexpected(static_cast<spi::error>(-s.result));
      return {st, s.payload.transferred, std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e == io::error::no_buffer_space ? spi::error::no_buffer_space
                              : e == io::error::canceled      ? spi::error::canceled
                                                              : spi::error::invalid_argument),
              0, std::move(l)};
    }
  };

  class device {
  public:
    device() noexcept = default;
    device(device&& o) noexcept
        : c_(std::exchange(o.c_, nullptr)), cfg_(o.cfg_), speed_(o.speed_) {}
    device& operator=(device&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
        cfg_ = o.cfg_;
        speed_ = o.speed_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease l, const spi::message& m,
                                            io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::aux_spi_params{cfg_, speed_, m}, t};
    }
    [[nodiscard]] const spi::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept {
      return c_ == nullptr ? 0 : c_->cfg_.core_hz / (2 * (speed_ + 1));
    }

  private:
    friend class aux_spi;
    device(aux_spi* c, const spi::device_config& cfg, std::uint32_t speed) noexcept
        : c_(c), cfg_(cfg), speed_(speed) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->unbind(cfg_.chip_select);
      c_ = nullptr;
    }
    aux_spi* c_ = nullptr;
    spi::device_config cfg_{};
    std::uint32_t speed_ = 0;
  };
  using device_type = device;

  // `aux`: the AUX block (its ENABLES); `bus`: this master's registers. Enables the master
  // in AUX_ENABLES (a read-modify-write: the mini UART shares it) and leaves it idle.
  aux_spi(Aux aux, B bus, Clock& clock, const aux_spi_config& cfg) noexcept
      : aux_(aux), bus_(bus), clock_(&clock), cfg_(cfg) {
    const std::uint32_t bit = cfg_.which == 2 ? 4u : 2u;
    aux_.template write<std::uint32_t>(
        aux_spi_regs::enables, aux_.template read<std::uint32_t>(aux_spi_regs::enables) | bit);
    idle();
  }
  aux_spi(const aux_spi&) = delete;
  aux_spi& operator=(const aux_spi&) = delete;

  [[nodiscard]] spi::result<device> attach(const spi::device_config& cfg) noexcept {
    if (auto r = spi::check_config(cfg); !r)
      return std::unexpected(r.error());
    if (cfg.chip_select >= aux_spi_chip_selects)
      return std::unexpected(spi::error::invalid_argument);
    const std::int32_t speed = aux_spi_speed(cfg_.core_hz, cfg.max_hz);
    if (speed < 0 || cfg_.core_hz == 0 || cfg.word_bits > aux_spi_max_word ||
        cfg.order != spi::bit_order::msb_first || cfg.duplex != spi::duplex::full ||
        spi::cpha(cfg.mode) || cfg.cs != spi::cs_polarity::active_low)
      return std::unexpected(spi::error::unsupported);
    const std::uint64_t clock_ns =
        2ull * (static_cast<std::uint32_t>(speed) + 1) * 1'000'000'000u / cfg_.core_hz;
    if (cfg.cs_setup_ns > clock_ns || cfg.cs_hold_ns > clock_ns / 2)
      return std::unexpected(spi::error::unsupported);
    if (bound_[cfg.chip_select])
      return std::unexpected(spi::error::in_use);
    bound_[cfg.chip_select] = true;
    released_[cfg.chip_select] = time::instant::min();
    return device(this, cfg, static_cast<std::uint32_t>(speed));
  }

  bool poll() noexcept {
    bool any = false;
    for (;;) {
      if (q_.complete_canceled(-static_cast<std::int64_t>(spi::error::canceled))) {
        any = true;
        continue;
      }
      if (active_ == nullptr) {
        if (!start_next())
          break;
        continue;
      }
      if (!step())
        break;
      any = true;
    }
    return any;
  }
  // As spi0's: the bound, the end of the head's idle time, or at once for a cancel.
  [[nodiscard]] time::instant next_due() const noexcept {
    if (q_.any_canceled())
      return time::instant::min();
    if (active_ != nullptr)
      return deadline_;
    return q_.empty() ? time::instant::max() : idle_until_;
  }

  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept {
    return q_.table().stats();
  }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }

private:
  void unbind(std::uint32_t cs) noexcept {
    if (cs < aux_spi_chip_selects)
      bound_[cs] = false;
  }
  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  // Disabled, the FIFOs cleared.
  void idle() noexcept {
    wr(aux_spi_regs::cntl0, aux_spi_regs::cntl0_clearfifo);
    wr(aux_spi_regs::cntl0, 0);
  }

  io::result<bool> submit(slot& s, const detail::aux_spi_params& p) noexcept {
    if (!spi::check(p.config, s.buffer.size(), p.msg))
      return std::unexpected(io::error::invalid_argument);
    s.payload.p = p;
    s.payload.cancel = false;
    s.payload.transferred = 0;
    q_.push(s);
    return false;
  }

  bool start_next() noexcept {
    io::op_id id{};
    slot* s = q_.front(id);
    if (s == nullptr) {
      idle_until_ = time::instant::min(); // a new transaction is looked at at once
      return false;
    }
    const detail::aux_spi_params& p = s->payload.p;
    const std::uint32_t cs = p.config.chip_select;
    const time::instant now = clock_->now();
    idle_until_ = released_[cs] + time::nanoseconds(p.config.cs_idle_ns);
    if (released_[cs] != time::instant::min() && now < idle_until_)
      return false;
    q_.pop();
    active_ = s;
    active_id_ = id;
    namespace r = aux_spi_regs;
    std::uint32_t c0 = (p.speed << r::speed_shift) | ((7u & ~(1u << cs)) << r::cs_shift) |
                       r::cntl0_var_width | r::cntl0_msbf_out | r::cntl0_enable;
    c0 |= spi::cpol(p.config.mode) ? r::cntl0_cpol | r::cntl0_out_rising : r::cntl0_in_rising;
    wr(r::cntl1, r::cntl1_msbf_in);
    wr(r::cntl0, r::cntl0_clearfifo);
    wr(r::cntl0, c0);
    bits_ = p.config.word_bits;
    wb_ = spi::word_bytes(bits_);
    words_ = s->buffer.size() / wb_;
    const std::uint32_t hz = cfg_.core_hz / (2 * (p.speed + 1));
    const std::uint64_t period = (1'000'000'000ull + hz - 1) / hz;
    const std::uint64_t clocks = std::uint64_t{bits_} * words_ + 2;
    deadline_ =
        now + time::nanoseconds(static_cast<std::int64_t>(2 * clocks * period)) + cfg_.slack;
    sent_ = got_ = 0;
    return true;
  }

  const spi::segment& segment_of(std::uint32_t byte) const noexcept {
    const spi::message& m = active_->payload.p.msg;
    std::uint32_t end = 0;
    for (std::size_t k = 0; k < m.count; ++k) {
      end += m.segments[k].bytes;
      if (byte < end)
        return m.segments[k];
    }
    return m.segments[m.count - 1];
  }

  bool step() noexcept {
    namespace r = aux_spi_regs;
    std::span<std::byte> buf = active_->buffer.bytes();
    const std::uint32_t mask = spi::word_mask(bits_);
    for (bool moved = true; moved;) {
      moved = false;
      std::uint32_t st = rd(r::stat);
      while (got_ < sent_ && (st & r::stat_rx_empty) == 0) {
        const std::uint32_t w = rd(r::io) & mask;
        if (segment_of(got_ * wb_).kind != spi::segment_kind::write)
          spi::store_word(buf, got_, bits_, w);
        ++got_;
        moved = true;
        st = rd(r::stat);
      }
      while (sent_ < words_ && sent_ - got_ < aux_spi_fifo && (st & r::stat_tx_full) == 0) {
        const spi::segment& seg = segment_of(sent_ * wb_);
        const std::uint32_t w = seg.kind == spi::segment_kind::read
                                    ? active_->payload.p.config.fill & mask
                                    : spi::load_word(buf, sent_, bits_);
        const std::uint32_t entry = (std::uint32_t{bits_} << r::width_shift) | (w << (24u - bits_));
        wr(sent_ + 1 == words_ ? r::io : r::txhold, entry);
        ++sent_;
        moved = true;
        st = rd(r::stat);
      }
    }
    if (got_ == words_) {
      const std::uint32_t st = rd(r::stat);
      if ((st & r::stat_busy) == 0) {
        const bool extra = (st & r::stat_rx_empty) == 0;
        release();
        return complete(words_ * wb_, extra ? spi::error::fault : spi::error{});
      }
    }
    if (clock_->now() < deadline_) {
      if constexpr (Interrupts)
        wr(r::cntl1,
           r::cntl1_msbf_in | (sent_ < words_ ? r::cntl1_txempty_irq : r::cntl1_idle_irq));
      return false;
    }
    ++timeouts_;
    release();
    return complete(got_ * wb_, spi::error::timeout);
  }

  void release() noexcept {
    if constexpr (Interrupts)
      wr(aux_spi_regs::cntl1, aux_spi_regs::cntl1_msbf_in);
    idle();
    released_[active_->payload.p.config.chip_select] = clock_->now();
  }

  bool complete(std::uint32_t transferred, spi::error e) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    q_.complete(active_id_, e == spi::error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  Aux aux_;
  B bus_;
  Clock* clock_;
  aux_spi_config cfg_;
  queue_type q_;
  std::array<bool, aux_spi_chip_selects> bound_{};
  std::array<time::instant, aux_spi_chip_selects> released_{
      time::instant::min(), time::instant::min(), time::instant::min()};
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{};
  // Until when the queue's head waits; min() while the queue is empty.
  time::instant idle_until_{};
  std::uint8_t bits_ = 8;
  std::uint32_t wb_ = 1, words_ = 0, sent_ = 0, got_ = 0;
  std::uint64_t timeouts_ = 0;
};

} // namespace vtr::bcm2835
