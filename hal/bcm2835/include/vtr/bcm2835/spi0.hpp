// The BCM2835 SPI0 block (`brcm,bcm2835-spi`, 0x7e204000), the no-OS implementation of
// decision 0088's SPI controller. Written from the BCM2835 ARM Peripherals manual,
// chapter 10 (the polled transfer of 10.6.2), and its errata (CDIV need only be even,
// not a power of two):
//   CS    0x00  CS 1:0, CPHA 2, CPOL 3, CLEAR 5:4 (TX, RX), CSPOL 6, TA 7, DMAEN 8,
//               INTD 9, INTR 10, ADCS 11, REN 12, LEN 13, DONE 16, RXD 17, TXD 18,
//               RXR 19, RXF 20, CSPOL0..2 21..23
//   FIFO  0x04  one byte a write or read in this (non-DMA) mode
//   CLK   0x08  CDIV: SCLK = core clock / CDIV (even; 0 is 65536)
//   DLEN  0x0c, LTOH 0x10, DC 0x14: DMA and LoSSI only (not used)
//
// A transaction, polled from poll():
//   - CS = the chip select, CPOL, CPHA, the CSPOLn bits of every bound active-high
//     device, CLEAR both FIFOs (TA off); CLK; then the same with TA: the chip select is
//     asserted and stays so for every segment.
//   - Bytes go into the FIFO while TXD; each byte clocked out brings one in, taken while
//     RXD: a write segment's are dropped, a read segment's (the fill byte out) and an
//     exchange segment's stored. A full receive FIFO stops the clock (RXF: "no further
//     serial data will be sent/received until data is read"), so nothing is lost.
//   - When every byte has come back and DONE is set, CS is written without TA: the chip
//     select is released. A byte left in the receive FIFO then is fault.
//   - No progress by the bound (twice the bus time plus a slack) is timeout: the FIFOs
//     cleared, TA off.
// Interrupts (the last template argument, off by default): the first time poll() has to
// wait for the bus it sets INTD (DONE: everything sent has been clocked) and INTR (RXR:
// the receive FIFO three quarters full, 48 bytes in with room to refill) in CS, for the
// rest of the transaction. Both are levels: poll() clears what raised them, by moving
// bytes or by ending the transaction, whose CS write has neither bit. The composition polls
// the driver when the line fires, re-arms the line afterwards, and disables it before it
// destroys the driver. Between two interrupts the clock stops rather than lose a byte, so a
// late poll costs only time. The bound stays: with its interrupts lost, a transfer that the
// FIFO holds completes there, and a longer one is timeout.
// The block does 8-bit words, most significant bit first, all four modes, active-low or
// active-high chip selects 0 and 1, full duplex; its chip select leads the first clock
// edge and trails the last by about half a clock, so cs_setup_ns and cs_hold_ns above
// that are unsupported. cs_idle_ns is kept by the driver: a device's next transaction
// starts no sooner after its last released its chip select.
// Not offered: LSB first, other word sizes and the 3-wire bidirectional mode (REN) are
// unsupported in attach; LoSSI; DMA (the polled path only); stopping a transaction
// mid-way on cancel (it finishes, as the contract allows).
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

namespace spi0_regs {
inline constexpr std::uint32_t cs = 0x00, fifo = 0x04, clk = 0x08, dlen = 0x0c, ltoh = 0x10,
                               dc = 0x14;
inline constexpr std::uint32_t cs_cpha = 1u << 2, cs_cpol = 1u << 3, cs_clear_tx = 1u << 4,
                               cs_clear_rx = 1u << 5, cs_cspol = 1u << 6, cs_ta = 1u << 7,
                               cs_dmaen = 1u << 8, cs_intd = 1u << 9, cs_intr = 1u << 10,
                               cs_adcs = 1u << 11, cs_ren = 1u << 12, cs_len = 1u << 13,
                               cs_done = 1u << 16, cs_rxd = 1u << 17, cs_txd = 1u << 18,
                               cs_rxr = 1u << 19, cs_rxf = 1u << 20, cs_cspol0 = 1u << 21;
} // namespace spi0_regs

inline constexpr std::uint32_t spi0_chip_selects = 2;
inline constexpr std::uint32_t spi0_max_cdiv = 65536;

// The smallest even CDIV with core_hz / CDIV <= max_hz, or 0 when 65536 is too fast.
constexpr std::uint32_t spi0_divider(std::uint32_t core_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0)
    return 0;
  std::uint64_t d = (std::uint64_t{core_hz} + max_hz - 1) / max_hz;
  if (d < 2)
    d = 2;
  d += d & 1u;
  return d > spi0_max_cdiv ? 0 : static_cast<std::uint32_t>(d);
}

struct spi0_config {
  std::uint32_t core_hz = 0;                    // required: the core clock feeding the block
  time::duration slack = time::milliseconds(2); // added to each transaction's bound
};

namespace detail {
struct spi0_params {
  spi::device_config config{};
  std::uint32_t cdiv = 0;
  spi::message msg{};
};
struct spi0_payload {
  spi0_params p{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

template <regs::bus B, time::clock Clock, std::size_t Depth = 8, bool Interrupts = false>
class spi0 {
  using queue_type = io::op_queue<detail::spi0_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;

  struct transfer_ops {
    using backend_type = spi0;
    using table_type = typename queue_type::table_type;
    using params_type = detail::spi0_params;
    using result_type = spi::completion;
    static table_type& table(spi0& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(spi0& c, slot& s, const params_type& p) noexcept {
      return c.submit(s, p);
    }
    static void cancel(spi0&, slot& s) noexcept { s.payload.cancel = true; }
    static result_type finish(spi0&, slot& s) noexcept {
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
    device(device&& o) noexcept : c_(std::exchange(o.c_, nullptr)), cfg_(o.cfg_), cdiv_(o.cdiv_) {}
    device& operator=(device&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
        cfg_ = o.cfg_;
        cdiv_ = o.cdiv_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease l, const spi::message& m,
                                            io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::spi0_params{cfg_, cdiv_, m}, t};
    }
    [[nodiscard]] const spi::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept {
      return c_ == nullptr ? 0 : c_->cfg_.core_hz / cdiv_;
    }

  private:
    friend class spi0;
    device(spi0* c, const spi::device_config& cfg, std::uint32_t cdiv) noexcept
        : c_(c), cfg_(cfg), cdiv_(cdiv) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->unbind(cfg_.chip_select);
      c_ = nullptr;
    }
    spi0* c_ = nullptr;
    spi::device_config cfg_{};
    std::uint32_t cdiv_ = 0;
  };
  using device_type = device;

  // `clock` outlives the controller. The block is left idle: TA off, FIFOs cleared.
  spi0(B bus, Clock& clock, const spi0_config& cfg) noexcept
      : bus_(bus), clock_(&clock), cfg_(cfg) {
    wr(spi0_regs::cs, spi0_regs::cs_clear_tx | spi0_regs::cs_clear_rx);
  }
  spi0(const spi0&) = delete;
  spi0& operator=(const spi0&) = delete;

  // Binds a chip select: invalid_argument for a malformed configuration or a chip select
  // past 1, unsupported for what the block cannot do (see the top of this file), in_use
  // when bound.
  [[nodiscard]] spi::result<device> attach(const spi::device_config& cfg) noexcept {
    if (auto r = spi::check_config(cfg); !r)
      return std::unexpected(r.error());
    if (cfg.chip_select >= spi0_chip_selects)
      return std::unexpected(spi::error::invalid_argument);
    const std::uint32_t cdiv = spi0_divider(cfg_.core_hz, cfg.max_hz);
    if (cdiv == 0 || cfg_.core_hz == 0 || cfg.word_bits != 8 ||
        cfg.order != spi::bit_order::msb_first || cfg.duplex != spi::duplex::full)
      return std::unexpected(spi::error::unsupported);
    const std::uint64_t half_clock_ns =
        std::uint64_t{cdiv} * 1'000'000'000u / (2ull * cfg_.core_hz);
    if (cfg.cs_setup_ns > half_clock_ns || cfg.cs_hold_ns > half_clock_ns)
      return std::unexpected(spi::error::unsupported);
    if (bound_[cfg.chip_select])
      return std::unexpected(spi::error::in_use);
    bound_[cfg.chip_select] = true;
    const std::uint32_t bit = spi0_regs::cs_cspol0 << cfg.chip_select;
    cspol_ = cfg.cs == spi::cs_polarity::active_high ? cspol_ | bit : cspol_ & ~bit;
    released_[cfg.chip_select] = time::instant::min();
    // The line's idle level follows its polarity now, not at its first transaction.
    wr(spi0_regs::cs, cspol_ | spi0_regs::cs_clear_tx | spi0_regs::cs_clear_rx);
    return device(this, cfg, cdiv);
  }

  // --- io::event_source -----------------------------------------------------------------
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
  // When poll() must run again at the latest: the active transaction's bound, or the end
  // of the idle time the next one waits for. At once while a queued transaction's cancel
  // waits for poll().
  [[nodiscard]] time::instant next_due() const noexcept {
    if (q_.any_canceled())
      return time::instant::min();
    if (active_ != nullptr)
      return deadline_;
    if (q_.empty())
      return time::instant::max();
    return idle_until_;
  }

  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept {
    return q_.table().stats();
  }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] B bus() const noexcept { return bus_; }

private:
  void unbind(std::uint32_t cs) noexcept {
    if (cs < spi0_chip_selects)
      bound_[cs] = false;
  }
  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }

  io::result<bool> submit(slot& s, const detail::spi0_params& p) noexcept {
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
    const detail::spi0_params& p = s->payload.p;
    const std::uint32_t cs = p.config.chip_select;
    const time::instant now = clock_->now();
    idle_until_ = released_[cs] + time::nanoseconds(p.config.cs_idle_ns);
    if (released_[cs] != time::instant::min() && now < idle_until_)
      return false; // the chip select has not been idle long enough
    q_.pop();
    active_ = s;
    active_id_ = id;
    std::uint32_t v = cs | cspol_;
    if (spi::cpha(p.config.mode))
      v |= spi0_regs::cs_cpha;
    if (spi::cpol(p.config.mode))
      v |= spi0_regs::cs_cpol;
    if (p.config.cs == spi::cs_polarity::active_high)
      v |= spi0_regs::cs_cspol;
    cs_ = v;
    wr(spi0_regs::clk, p.cdiv == spi0_max_cdiv ? 0u : p.cdiv);
    wr(spi0_regs::cs, v | spi0_regs::cs_clear_tx | spi0_regs::cs_clear_rx);
    wr(spi0_regs::cs, v | spi0_regs::cs_ta);
    const std::uint32_t hz = cfg_.core_hz / p.cdiv;
    const std::uint64_t period = (1'000'000'000ull + hz - 1) / hz;
    const std::uint64_t bits = 8ull * s->buffer.size() + 2;
    deadline_ = now + time::nanoseconds(static_cast<std::int64_t>(2 * bits * period)) + cfg_.slack;
    sent_ = got_ = 0;
    return true;
  }

  // The segment holding byte i of the buffer.
  const spi::segment& segment_of(std::uint32_t i) const noexcept {
    const spi::message& m = active_->payload.p.msg;
    std::uint32_t end = 0;
    for (std::size_t k = 0; k < m.count; ++k) {
      end += m.segments[k].bytes;
      if (i < end)
        return m.segments[k];
    }
    return m.segments[m.count - 1];
  }

  bool step() noexcept {
    std::span<std::byte> buf = active_->buffer.bytes();
    const auto total = static_cast<std::uint32_t>(buf.size());
    const auto fill = static_cast<std::uint32_t>(active_->payload.p.config.fill & 0xffu);
    for (bool moved = true; moved;) {
      moved = false;
      std::uint32_t st = rd(spi0_regs::cs);
      while (got_ < sent_ && (st & spi0_regs::cs_rxd) != 0) {
        const auto b = static_cast<std::byte>(rd(spi0_regs::fifo) & 0xffu);
        if (segment_of(got_).kind != spi::segment_kind::write)
          buf[got_] = b;
        ++got_;
        moved = true;
        st = rd(spi0_regs::cs);
      }
      while (sent_ < total && (st & spi0_regs::cs_txd) != 0) {
        wr(spi0_regs::fifo, segment_of(sent_).kind == spi::segment_kind::read
                                ? fill
                                : static_cast<std::uint32_t>(buf[sent_]));
        ++sent_;
        moved = true;
        st = rd(spi0_regs::cs);
      }
    }
    if (got_ == total) {
      const std::uint32_t st = rd(spi0_regs::cs);
      if ((st & spi0_regs::cs_done) != 0) {
        const bool extra = (st & spi0_regs::cs_rxd) != 0;
        release();
        return complete(total, extra ? spi::error::fault : spi::error{});
      }
    }
    if (clock_->now() < deadline_) {
      if constexpr (Interrupts) {
        constexpr std::uint32_t enables = spi0_regs::cs_intd | spi0_regs::cs_intr;
        if ((cs_ & enables) == 0) {
          cs_ |= enables;
          wr(spi0_regs::cs, cs_ | spi0_regs::cs_ta);
        }
      }
      return false;
    }
    ++timeouts_;
    release();
    return complete(got_, spi::error::timeout);
  }

  // TA off (the chip select released) and the FIFOs cleared.
  void release() noexcept {
    if constexpr (Interrupts)
      cs_ &= ~(spi0_regs::cs_intd | spi0_regs::cs_intr);
    wr(spi0_regs::cs, cs_ | spi0_regs::cs_clear_tx | spi0_regs::cs_clear_rx);
    released_[active_->payload.p.config.chip_select] = clock_->now();
  }

  bool complete(std::uint32_t transferred, spi::error e) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    q_.complete(active_id_, e == spi::error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  B bus_;
  Clock* clock_;
  spi0_config cfg_;
  queue_type q_;
  std::array<bool, spi0_chip_selects> bound_{};
  std::array<time::instant, spi0_chip_selects> released_{time::instant::min(),
                                                         time::instant::min()};
  std::uint32_t cspol_ = 0;
  std::uint32_t cs_ = 0; // CS for the active transaction, without TA and the CLEAR bits
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{};
  // Until when the queue's head waits; min() while the queue is empty.
  time::instant idle_until_{};
  std::uint32_t sent_ = 0, got_ = 0;
  std::uint64_t timeouts_ = 0;
};

} // namespace vtr::bcm2835
