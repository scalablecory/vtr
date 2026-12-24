// The SiFive SPI block (`sifive,spi0`; the QSPI controllers of the FU540-C000), a no-OS
// implementation of decision 0088's SPI controller. Written from the SiFive FU540-C000
// Manual v1p4, chapter 16:
//   sckdiv 0x00  SCK = input clock / (2 (div + 1))   sckmode 0x04  pha 0, pol 1
//   csid   0x10  the chip select in use              csdef   0x14  each one's idle level
//   csmode 0x18  AUTO 0, HOLD 2, OFF 3
//   delay0 0x28  cssck 7:0, sckcs 23:16, in SCK periods; delay1 0x2c  intercs, interxfr
//   fmt    0x40  proto 1:0, endian 2, dir 3 (1: nothing is received), len 19:16
//   txdata 0x48  data 7:0, full 31                   rxdata  0x4c  data 7:0, empty 31
//   fctrl  0x60  en 0: the memory-mapped reads (controllers with a flash interface)
//   ie     0x70  the interrupts, left off
// The manual's formula for SCK is a picture that was not read: it is Linux's
// (`drivers/spi/spi-sifive.c`). So is the depth of the FIFOs, 8 frames each.
//
// A transaction, polled from poll():
//   - sckdiv, sckmode, csid, delay0 and fmt for the device, then csmode = HOLD: the chip
//     select is asserted with the first frame and stays so.
//   - A frame goes into the transmit FIFO while it is not full and fewer than fifo_depth
//     frames are on their way: each brings one back, and the manual does not say what a full
//     receive FIFO does with one more. A write segment's are dropped, a read segment's (the
//     fill byte out) and an exchange segment's stored.
//   - When every frame has come back, csmode = AUTO, which releases the chip select. A frame
//     more than was sent is fault.
//   - No end by the bound (twice the bus time plus a slack) is timeout. The FIFOs cannot be
//     cleared, so the frames still in them are remembered: csmode = OFF keeps them from any
//     device, and the next transaction begins when they are out, within its own bound.
// The block does frames of 8 bits here, all four modes, either bit order, either chip-select
// polarity, full duplex on one data line each way. cs_idle_ns is kept by the driver.
// Not offered: other frame sizes, two and four data lines, memory-mapped reads, interrupts,
// stopping a transaction mid-way on cancel (it finishes, as the contract allows).
//
// The queue, the segments and the bound are as in hal/bcm2835's spi0.hpp: a change to those
// is due in both.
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

namespace vtr::sifive {

namespace spi_regs {
inline constexpr std::uint32_t sckdiv = 0x00, sckmode = 0x04, csid = 0x10, csdef = 0x14,
                               csmode = 0x18, delay0 = 0x28, delay1 = 0x2c, fmt = 0x40,
                               txdata = 0x48, rxdata = 0x4c, fctrl = 0x60, ie = 0x70;
inline constexpr std::uint32_t sckmode_pha = 1u << 0, sckmode_pol = 1u << 1;
inline constexpr std::uint32_t csmode_auto = 0, csmode_hold = 2, csmode_off = 3;
inline constexpr std::uint32_t fmt_lsb_first = 1u << 2, fmt_tx_only = 1u << 3, fmt_len_8 = 8u << 16;
inline constexpr std::uint32_t data_flag = 1u << 31; // txdata: full; rxdata: empty
} // namespace spi_regs

inline constexpr std::uint32_t spi_max_div = 4095; // the 12 bits the register's table gives
inline constexpr std::uint32_t spi_max_chip_selects = 4;

// The smallest div with input_hz / (2 (div + 1)) <= max_hz, or a value above spi_max_div when
// there is none.
constexpr std::uint32_t spi_divider(std::uint32_t input_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0)
    return spi_max_div + 1;
  const std::uint64_t twice = 2ull * max_hz;
  const std::uint64_t whole = (input_hz + twice - 1) / twice;
  if (whole > std::uint64_t{spi_max_div} + 1)
    return spi_max_div + 1;
  return whole == 0 ? 0 : static_cast<std::uint32_t>(whole - 1);
}

// What the block is wired to.
struct spi_config {
  std::uint32_t input_hz = 0;     // required: the bus clock that feeds the block (tlclk)
  std::uint32_t chip_selects = 1; // the instance's cs_width, 1 to spi_max_chip_selects
  // The instance has the flash interface (QSPI 0 and 1 of the FU540), whose memory-mapped
  // mode is on after reset: the driver turns it off. Without it every transfer times out.
  bool flash_interface = false;
  time::duration slack = time::milliseconds(2); // added to each transaction's bound

  [[nodiscard]] constexpr bool valid() const noexcept {
    return input_hz >= 2 && chip_selects >= 1 && chip_selects <= spi_max_chip_selects &&
           slack >= time::duration{};
  }
};

namespace detail {
// How a device's transactions set the block up.
struct spi_setup {
  spi::device_config config{};
  std::uint32_t div = 0;
  std::uint32_t delay0 = 0;
};
struct spi_request {
  spi_setup setup{};
  spi::message msg{};
};
struct spi_payload {
  spi_request request{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

// See the header comment.
template <regs::bus B, time::clock Clock, std::size_t Depth = 8>
class spi_controller {
  using queue_type = io::op_queue<detail::spi_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;
  static constexpr std::uint32_t fifo_depth = 8;

  // For the awaiter only.
  struct transfer_ops {
    using backend_type = spi_controller;
    using table_type = typename queue_type::table_type;
    using params_type = detail::spi_request;
    using result_type = spi::completion;
    static table_type& table(spi_controller& self) noexcept { return self.q_.table(); }
    static io::result<bool> submit(spi_controller& self, slot& taken,
                                   const params_type& request) noexcept {
      return self.submit(taken, request);
    }
    static void cancel(spi_controller&, slot& taken) noexcept { taken.payload.cancel = true; }
    static result_type finish(spi_controller&, slot& taken) noexcept {
      spi::result<void> status{};
      if (0 > taken.result)
        status = std::unexpected(static_cast<spi::error>(-taken.result));
      return {status, taken.payload.transferred, std::move(taken.buffer)};
    }
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept {
      return {std::unexpected(why == io::error::no_buffer_space ? spi::error::no_buffer_space
                              : why == io::error::canceled      ? spi::error::canceled
                                                                : spi::error::invalid_argument),
              0, std::move(buffer)};
    }
  };

  // A chip select's binding (spi::device). It must not outlive the controller.
  class device {
  public:
    device() noexcept = default;
    device(device&& other) noexcept : c_(std::exchange(other.c_, nullptr)), setup_(other.setup_) {}
    device& operator=(device&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
        setup_ = other.setup_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease buffer, const spi::message& message,
                                            io::cancel_token token = {}) noexcept {
      return {*c_, std::move(buffer), detail::spi_request{setup_, message}, token};
    }
    [[nodiscard]] const spi::device_config& config() const noexcept { return setup_.config; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept {
      return c_ == nullptr ? 0 : c_->hz_at(setup_.div);
    }

  private:
    friend class spi_controller;
    device(spi_controller* c, const detail::spi_setup& setup) noexcept : c_(c), setup_(setup) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->bound_[setup_.config.chip_select] = false;
      c_ = nullptr;
    }
    spi_controller* c_ = nullptr;
    detail::spi_setup setup_{};
  };
  using device_type = device;

  // `clock` outlives the controller. The block is left idle: no interrupt, no memory-mapped
  // mode, every chip select high and released. With a configuration that is not valid(),
  // attach() refuses every device.
  spi_controller(B bus, Clock& clock, const spi_config& cfg) noexcept
      : bus_(bus), clock_(&clock), cfg_(cfg) {
    wr(spi_regs::ie, 0);
    if (cfg_.flash_interface)
      wr(spi_regs::fctrl, 0);
    wr(spi_regs::csmode, spi_regs::csmode_auto);
    wr(spi_regs::delay1, 1); // the reset value: a period between two chip selects
    if (cfg_.valid())
      wr(spi_regs::csdef, csdef_ = (1u << cfg_.chip_selects) - 1u);
  }
  spi_controller(const spi_controller&) = delete;
  spi_controller& operator=(const spi_controller&) = delete;

  // Binds a chip select: invalid_argument for a malformed configuration or a chip select the
  // instance does not have, unsupported for what the block cannot do (see the top of this
  // file) and for a rate, a setup or a hold time it cannot give, in_use when bound.
  [[nodiscard]] spi::result<device> attach(const spi::device_config& cfg) noexcept {
    if (auto r = spi::check_config(cfg); !r)
      return std::unexpected(r.error());
    if (!cfg_.valid() || cfg.chip_select >= cfg_.chip_selects)
      return std::unexpected(spi::error::invalid_argument);
    const std::uint32_t div = spi_divider(cfg_.input_hz, cfg.max_hz);
    if (div > spi_max_div || hz_at(div) == 0 || cfg.word_bits != 8 ||
        cfg.duplex != spi::duplex::full)
      return std::unexpected(spi::error::unsupported);
    const std::uint64_t setup = periods(cfg.cs_setup_ns, div), hold = periods(cfg.cs_hold_ns, div);
    if (setup > 255 || hold > 255)
      return std::unexpected(spi::error::unsupported);
    if (bound_[cfg.chip_select])
      return std::unexpected(spi::error::in_use);
    bound_[cfg.chip_select] = true;
    released_[cfg.chip_select] = time::instant::min();
    // The line's idle level follows its polarity now, not at its first transaction.
    const std::uint32_t bit = 1u << cfg.chip_select;
    csdef_ = cfg.cs == spi::cs_polarity::active_low ? csdef_ | bit : csdef_ & ~bit;
    wr(spi_regs::csdef, csdef_);
    return device(this, {cfg, div, static_cast<std::uint32_t>(setup | hold << 16)});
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
  // When poll() must run again at the latest: the active transaction's bound, the end of the
  // idle time the next one waits for, or at once after a queued one's cancel. The block raises
  // no interrupt, so a composition that waits for this alone sees every transaction end at its
  // bound.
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

private:
  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  [[nodiscard]] std::uint32_t hz_at(std::uint32_t div) const noexcept {
    return cfg_.input_hz / (2 * (div + 1));
  }
  // SCK periods that last at least `ns`, and at least one.
  [[nodiscard]] std::uint64_t periods(std::uint32_t ns, std::uint32_t div) const noexcept {
    const std::uint64_t scale = 2'000'000'000ull * (div + 1);
    const std::uint64_t n = (std::uint64_t{ns} * cfg_.input_hz + scale - 1) / scale;
    return n == 0 ? 1 : n;
  }

  io::result<bool> submit(slot& s, const detail::spi_request& request) noexcept {
    if (!spi::check(request.setup.config, s.buffer.size(), request.msg))
      return std::unexpected(io::error::invalid_argument);
    s.payload.request = request;
    s.payload.cancel = false;
    s.payload.transferred = 0;
    q_.push(s);
    return false;
  }

  bool start_next() noexcept {
    io::op_id id{};
    slot* s = q_.front(id);
    if (s == nullptr) {
      idle_until_ = time::instant::min(); // what was waited for is gone, canceled
      return false;
    }
    const detail::spi_setup& setup = s->payload.request.setup;
    const std::uint32_t cs = setup.config.chip_select;
    const time::instant now = clock_->now();
    idle_until_ = released_[cs] + time::nanoseconds(setup.config.cs_idle_ns);
    if (released_[cs] != time::instant::min() && now < idle_until_)
      return false; // the chip select has not been idle long enough
    q_.pop();
    active_ = s;
    active_id_ = id;
    const std::uint32_t hz = hz_at(setup.div);
    const std::uint64_t period = (1'000'000'000ull + hz - 1) / hz;
    const std::uint64_t clocks =
        8ull * (s->buffer.size() + owed_) + (setup.delay0 & 0xffu) + (setup.delay0 >> 16) + 2;
    deadline_ =
        now + time::nanoseconds(static_cast<std::int64_t>(2 * clocks * period)) + cfg_.slack;
    sent_ = got_ = 0;
    selected_ = false;
    return true;
  }

  // Sets the block up for the active transaction. No frame is on its way.
  void select() noexcept {
    const detail::spi_setup& setup = active_->payload.request.setup;
    const spi::device_config& c = setup.config;
    wr(spi_regs::csmode, spi_regs::csmode_auto);
    wr(spi_regs::sckdiv, setup.div);
    wr(spi_regs::sckmode, (spi::cpha(c.mode) ? spi_regs::sckmode_pha : 0u) |
                              (spi::cpol(c.mode) ? spi_regs::sckmode_pol : 0u));
    wr(spi_regs::csid, c.chip_select);
    wr(spi_regs::delay0, setup.delay0);
    wr(spi_regs::fmt,
       spi_regs::fmt_len_8 | (c.order == spi::bit_order::lsb_first ? spi_regs::fmt_lsb_first : 0u));
    // What a fault left in the receive FIFO is not this transaction's.
    for (std::uint32_t i = 0; i < fifo_depth && (rd(spi_regs::rxdata) & spi_regs::data_flag) == 0;)
      ++i;
    wr(spi_regs::csmode, spi_regs::csmode_hold);
    selected_ = true;
  }

  // The kind of the segment that holds byte i of the buffer.
  [[nodiscard]] spi::segment_kind kind_of(std::uint32_t i) const noexcept {
    const spi::message& m = active_->payload.request.msg;
    std::uint32_t end = 0;
    for (std::size_t k = 0; k + 1 < m.count; ++k) {
      end += m.segments[k].bytes;
      if (i < end)
        return m.segments[k].kind;
    }
    return m.segments[m.count - 1].kind;
  }

  bool step() noexcept {
    while (owed_ > 0 && (rd(spi_regs::rxdata) & spi_regs::data_flag) == 0)
      --owed_;
    if (owed_ == 0) {
      if (!selected_)
        select();
      move_frames();
      const auto total = static_cast<std::uint32_t>(active_->buffer.size());
      if (got_ == total) {
        const bool extra = (rd(spi_regs::rxdata) & spi_regs::data_flag) == 0;
        return complete(total, extra ? spi::error::fault : spi::error{});
      }
    }
    if (clock_->now() < deadline_)
      return false;
    ++timeouts_;
    owed_ += sent_ - got_;
    return complete(got_, spi::error::timeout);
  }

  // Takes what has come in and puts in what there is room for, until neither moves.
  void move_frames() noexcept {
    std::span<std::byte> buf = active_->buffer.bytes();
    const auto total = static_cast<std::uint32_t>(buf.size());
    const auto fill =
        static_cast<std::uint32_t>(active_->payload.request.setup.config.fill & 0xffu);
    for (bool moved = true; moved;) {
      moved = false;
      while (got_ < sent_) {
        const std::uint32_t v = rd(spi_regs::rxdata);
        if ((v & spi_regs::data_flag) != 0)
          break;
        if (kind_of(got_) != spi::segment_kind::write)
          buf[got_] = static_cast<std::byte>(v & 0xffu);
        ++got_;
        moved = true;
      }
      while (sent_ < total && sent_ - got_ < fifo_depth &&
             (rd(spi_regs::txdata) & spi_regs::data_flag) == 0) {
        wr(spi_regs::txdata, kind_of(sent_) == spi::segment_kind::read
                                 ? fill
                                 : static_cast<std::uint32_t>(buf[sent_]));
        ++sent_;
        moved = true;
      }
    }
  }

  // Releases the chip select and ends the active transaction.
  bool complete(std::uint32_t transferred, spi::error e) noexcept {
    wr(spi_regs::csmode, owed_ == 0 ? spi_regs::csmode_auto : spi_regs::csmode_off);
    slot* s = std::exchange(active_, nullptr);
    released_[s->payload.request.setup.config.chip_select] = clock_->now();
    s->payload.transferred = transferred;
    q_.complete(active_id_, e == spi::error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  B bus_;
  Clock* clock_;
  spi_config cfg_;
  queue_type q_;
  std::array<bool, spi_max_chip_selects> bound_{};
  // When each chip select was last released; min(): not since it was bound.
  std::array<time::instant, spi_max_chip_selects> released_{};
  std::uint32_t csdef_ = 0;
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{}, idle_until_{};
  // Of the active transaction: frames put in and taken out, and whether select() has run.
  std::uint32_t sent_ = 0, got_ = 0;
  bool selected_ = false;
  std::uint32_t owed_ = 0; // frames of transactions that timed out, still to come back
  std::uint64_t timeouts_ = 0;
};

} // namespace vtr::sifive
