// The BCM2835 BSC (Broadcom Serial Controller, `brcm,bcm2835-i2c`: BSC0 at 0x7e205000,
// BSC1 at 0x7e804000, BSC2 at 0x7e805000), the no-OS implementation of decision 0088's
// I²C controller. Written from the BCM2835 ARM Peripherals manual, chapter 3, its
// errata, and the sequence Linux's i2c-bcm2835 uses for repeated STARTs:
//   C     0x00  I2CEN 15, INTR 10, INTT 9, INTD 8, ST 7, CLEAR 5:4, READ 0
//   S     0x04  CLKT 9, ERR 8 (W1C), RXF 7, TXE 6, RXD 5, TXD 4, RXR 3, TXW 2,
//               DONE 1 (W1C), TA 0
//   DLEN  0x08  bytes to move; read while TA or DONE: the bytes still to move
//   A     0x0c  the 7-bit address
//   FIFO  0x10  16 bytes each way
//   DIV   0x14  CDIV: SCL = core clock / CDIV (even; 0 is 32768)
//   DEL   0x18  FEDL 31:16, REDL 15:0: data delays in core clocks
//   CLKT  0x1c  TOUT: SCL cycles a target may stretch before CLKT is set
//
// The driver is polled: poll() moves bytes between the lease and the FIFO, starts the
// next segment and completes the transaction. A transaction:
//   - DIV, DEL and CLKT for the device's rate; A; status cleared (write 1); the FIFO
//     cleared with C = CLEAR alone (I2CEN off: QEMU starts a transfer on any write of
//     I2CEN); DLEN and C = I2CEN | ST (| READ) for the first segment.
//   - A write segment's bytes go into the FIFO while TXD says there is room.
//   - A repeated START: when every byte of a write segment has left the FIFO (DLEN reads
//     0 and TXE is set: a DLEN of 0 with bytes still queued is the segment before, its
//     START not taken yet) and the controller has not finished (no DONE), the next
//     segment's DLEN and C = I2CEN | ST (| READ) are written; the controller sends the
//     repeated START when the last byte is out.
//   - Too late for that, the controller has sent STOP, and what follows is a new transfer.
//     The transaction is then fault, and missed_restarts() counts it, unless
//     bsc_config::restart_may_become_stop_start allows it. It shows in one of two ways:
//     DONE is set before the START was queued, and the next segment is not sent; or DONE
//     and TA are both set on the queued segment (the START was queued while the STOP went
//     out), which runs to its end, for stopping it could leave a device holding SDA.
//     A queued segment that ended before any poll saw it under way without DONE cannot be
//     told from the second: fault as well.
//   - A read segment's bytes are taken from the FIFO while RXD is set; a read segment
//     must be the last (the block cannot queue a START behind a read: unsupported).
//   - DONE ends the transaction: every byte moved and none left in a FIFO is success,
//     anything less is fault.
// Interrupts (the last template argument, off by default). C is written once a segment (a
// second write of it could start a transfer), with INTD (DONE) and, for a write, INTT
// (TXW: the FIFO under a quarter full with bytes of the segment still to come) or, for a
// read, INTR (RXR: three quarters full). All are levels poll() clears: by filling, by
// draining, by writing DONE, or by C = CLEAR at the transaction's end. Nothing interrupts
// when a write segment's last byte leaves the FIFO, which is when the next segment's START
// must be queued, so next_due() is then the middle of that byte's time on the wire,
// worked out from DLEN: about four and a half SCL clocks (11 us at 400 kHz) either way. A
// composition that polls later than that can miss the restart, as a late polled one does.
// It polls the driver when the line fires, re-arms the line afterwards, and disables it
// before it destroys the driver. The bound stays: with its interrupts lost, a transfer
// that the FIFO holds completes there (one with a repeated START can be fault), and a
// longer one is timeout.
// Failures:
//   ERR (a NACK) and CLKT (a stretch past TOUT) end it, then C = CLEAR and the status
//   cleared. DLEN tells which byte: the model reads it as decremented when a byte leaves
//   the FIFO for the wire (see "Known hazards" in the README for what is assumed). ERR
//   with no byte of the segment taken is nack_address, with k taken nack_data at byte
//   k - 1. ERR after a repeated START was queued is placed by DLEN: when it still reads
//   0 with the new segment's bytes unsent (or none of a read taken), the new segment never
//   began, and it is the last byte of the segment before that was refused (nack_data
//   there; clock_stretch_timeout for CLKT); otherwise the new segment's byte as above.
//   No progress by the transaction's bound (twice its bus time, plus the stretch bound
//   and a slack) is timeout: C = CLEAR stops the controller.
// Not offered: 10-bit addresses (unsupported in attach), arbitration (the block is the
// only controller and does not detect another), bus recovery (it has no line sense; a
// stuck SCL ends as clock_stretch_timeout, a stuck SDA reads as acknowledgements),
// stopping a transaction mid-way on cancel (it finishes; the contract allows it).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace bsc_regs {
inline constexpr std::uint32_t c = 0x00, s = 0x04, dlen = 0x08, a = 0x0c, fifo = 0x10, div = 0x14,
                               del = 0x18, clkt = 0x1c;
inline constexpr std::uint32_t c_i2cen = 1u << 15, c_intr = 1u << 10, c_intt = 1u << 9,
                               c_intd = 1u << 8, c_st = 1u << 7, c_clear = 3u << 4, c_read = 1u;
inline constexpr std::uint32_t s_clkt = 1u << 9, s_err = 1u << 8, s_rxf = 1u << 7, s_txe = 1u << 6,
                               s_rxd = 1u << 5, s_txd = 1u << 4, s_rxr = 1u << 3, s_txw = 1u << 2,
                               s_done = 1u << 1, s_ta = 1u;
} // namespace bsc_regs

inline constexpr std::uint32_t bsc_fifo_depth = 16;
inline constexpr std::uint32_t bsc_max_cdiv = 0xfffe;    // CDIV's 16 bits, even
inline constexpr std::uint32_t bsc_max_segment = 0xffff; // DLEN's width

// The divider for a device whose highest rate is max_hz: the smallest even CDIV with
// core_hz / CDIV <= max_hz, or 0 when even bsc_max_cdiv is too fast.
constexpr std::uint32_t bsc_divider(std::uint32_t core_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0)
    return 0;
  std::uint64_t d = (std::uint64_t{core_hz} + max_hz - 1) / max_hz;
  if (d < 2)
    d = 2;
  d += d & 1u;
  return d > bsc_max_cdiv ? 0 : static_cast<std::uint32_t>(d);
}

struct bsc_config {
  std::uint32_t core_hz = 0;      // required: the core clock feeding the block
  std::uint32_t max_hz = 400'000; // the bus's highest rate (its pull-ups, its devices)
  time::duration stretch_bound = time::milliseconds(25); // CLKT (SMBus's tTIMEOUT)
  time::duration slack = time::milliseconds(2);          // added to each transaction's bound
  // Every device on the bus accepts STOP and START where a transaction asks for a repeated
  // START. Without it a transaction whose START comes too late is fault. With it the
  // transaction goes on and succeeds, and on a chip that drops its register pointer at STOP
  // (or on a bus with another master) the bytes read are another register's, reported as a
  // success. An EEPROM keeps its pointer; read the chip's datasheet for others.
  bool restart_may_become_stop_start = false;
};

namespace detail {
struct bsc_params {
  i2c::device_config config{};
  std::uint32_t cdiv = 0;
  i2c::message msg{};
};
struct bsc_payload {
  bsc_params p{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
// When an interrupt-driven controller must look for a write segment's end; a polled one
// holds nothing.
struct bsc_wake {
  time::instant at = time::instant::max();
};
struct bsc_no_wake {};
} // namespace detail

template <regs::bus B, time::clock Clock, std::size_t Depth = 8, std::size_t Devices = 8,
          bool Interrupts = false>
class bsc {
  using queue_type = io::op_queue<detail::bsc_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;

  struct transfer_ops {
    using backend_type = bsc;
    using table_type = typename queue_type::table_type;
    using params_type = detail::bsc_params;
    using result_type = i2c::completion;
    static table_type& table(bsc& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(bsc& c, slot& s, const params_type& p) noexcept {
      return c.submit(s, p);
    }
    static void cancel(bsc&, slot& s) noexcept { s.payload.cancel = true; }
    static result_type finish(bsc&, slot& s) noexcept {
      i2c::result<void> st{};
      if (0 > s.result)
        st = std::unexpected(static_cast<i2c::error>(-s.result));
      return {st, s.payload.transferred, std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e == io::error::no_buffer_space ? i2c::error::no_buffer_space
                              : e == io::error::canceled      ? i2c::error::canceled
                              : e == io::error::unsupported   ? i2c::error::unsupported
                                                              : i2c::error::invalid_argument),
              0, std::move(l)};
    }
  };

  // One address on this controller.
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

    io::slot_awaiter<transfer_ops> transfer(vtr::lease l, const i2c::message& m,
                                            io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::bsc_params{cfg_, cdiv_, m}, t};
    }
    [[nodiscard]] const i2c::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept {
      return c_ == nullptr ? 0 : c_->cfg_.core_hz / cdiv_;
    }

  private:
    friend class bsc;
    device(bsc* c, const i2c::device_config& cfg, std::uint32_t cdiv) noexcept
        : c_(c), cfg_(cfg), cdiv_(cdiv) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->unbind(cfg_.address);
      c_ = nullptr;
    }
    bsc* c_ = nullptr;
    i2c::device_config cfg_{};
    std::uint32_t cdiv_ = 0;
  };
  using device_type = device;

  // `clock` outlives the controller. The block is left stopped: C = CLEAR, status cleared.
  bsc(B bus, Clock& clock, const bsc_config& cfg) noexcept : bus_(bus), clock_(&clock), cfg_(cfg) {
    stop_controller();
  }
  bsc(const bsc&) = delete;
  bsc& operator=(const bsc&) = delete;

  // Binds an address: invalid_argument for a malformed one, unsupported for a 10-bit
  // address or a rate below core_hz / bsc_max_cdiv (or no core clock), in_use when bound.
  [[nodiscard]] i2c::result<device> attach(const i2c::device_config& cfg) noexcept {
    if (auto r = i2c::check_config(cfg); !r)
      return std::unexpected(r.error());
    const std::uint32_t limit = cfg.max_hz < cfg_.max_hz ? cfg.max_hz : cfg_.max_hz;
    const std::uint32_t cdiv = bsc_divider(cfg_.core_hz, limit);
    if (cfg.address.ten_bit || cdiv == 0 || cfg_.core_hz == 0)
      return std::unexpected(i2c::error::unsupported);
    for (const auto& b : bound_)
      if (b.used && b.a == cfg.address)
        return std::unexpected(i2c::error::in_use);
    for (auto& b : bound_)
      if (!b.used) {
        b = {cfg.address, true};
        return device(this, cfg, cdiv);
      }
    return std::unexpected(i2c::error::no_buffer_space);
  }

  // --- io::event_source -----------------------------------------------------------------
  // Completes queued transactions that were canceled, moves the active one on and starts
  // the next. True if it completed one.
  bool poll() noexcept {
    bool any = false;
    for (;;) {
      if (q_.complete_canceled(-static_cast<std::int64_t>(i2c::error::canceled))) {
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
  // When poll() must run again at the latest: the active transaction's bound, or with
  // interrupts the time to queue a repeated START. At once while a queued transaction's
  // cancel waits for poll().
  [[nodiscard]] time::instant next_due() const noexcept {
    if (q_.any_canceled())
      return time::instant::min();
    if constexpr (Interrupts)
      if (active_ != nullptr && wake_.at < deadline_)
        return wake_.at;
    if (active_ != nullptr)
      return deadline_;
    return q_.empty() ? time::instant::max() : time::instant::min();
  }

  // --- observation ------------------------------------------------------------------------
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept {
    return q_.table().stats();
  }
  // Repeated STARTs that became STOP and START, or may have, because the controller had
  // finished the segment before the driver queued the next (poll() ran late, or QEMU, which
  // finishes a segment the moment its last byte is written). It tells a transaction that
  // was fault for this from any other fault; with restart_may_become_stop_start one that no
  // poll saw is not counted.
  [[nodiscard]] std::uint64_t missed_restarts() const noexcept { return missed_restarts_; }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] B bus() const noexcept { return bus_; }

private:
  struct binding {
    i2c::address a{};
    bool used = false;
  };
  void unbind(i2c::address a) noexcept {
    for (auto& b : bound_)
      if (b.used && b.a == a)
        b.used = false;
  }

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  void stop_controller() noexcept {
    wr(bsc_regs::c, bsc_regs::c_clear);
    wr(bsc_regs::s, bsc_regs::s_clkt | bsc_regs::s_err | bsc_regs::s_done);
  }

  io::result<bool> submit(slot& s, const detail::bsc_params& p) noexcept {
    if (!i2c::check(s.buffer.size(), p.msg))
      return std::unexpected(io::error::invalid_argument);
    for (std::size_t i = 0; i < p.msg.count; ++i) {
      const auto& seg = p.msg.segments[i];
      if (seg.bytes > bsc_max_segment ||
          (seg.kind == i2c::segment_kind::read && i + 1 != p.msg.count))
        return std::unexpected(io::error::unsupported);
    }
    s.payload.p = p;
    s.payload.cancel = false;
    s.payload.transferred = 0;
    q_.push(s);
    return false;
  }

  bool reading() const noexcept {
    return active_->payload.p.msg.segments[seg_].kind == i2c::segment_kind::read;
  }
  std::uint32_t seg_len() const noexcept { return active_->payload.p.msg.segments[seg_].bytes; }
  bool last_segment() const noexcept { return seg_ + 1u == active_->payload.p.msg.count; }

  // Writes DLEN and C for segment seg_ (a START, or a repeated START while one is on).
  void start_segment() noexcept {
    std::uint32_t start = bsc_regs::c_i2cen | bsc_regs::c_st | (reading() ? bsc_regs::c_read : 0u);
    if constexpr (Interrupts)
      start |= bsc_regs::c_intd | (reading() ? bsc_regs::c_intr : bsc_regs::c_intt);
    wr(bsc_regs::dlen, seg_len());
    wr(bsc_regs::c, start);
    pos_ = 0;
  }

  // Interrupts: at `seen` the segment's bytes were all queued and `left` of them (at least
  // one) had not left the FIFO. The byte on the wire has at most 9 clocks to go, so the last
  // one begins in the 9 clocks before seen + 9 * left. Half a byte before that it is on the
  // wire, or the look comes early and the next one, half a byte on, finds it there: either
  // way half a byte or more is left to queue the START in.
  void wake_for_restart(time::instant seen, std::uint32_t left) noexcept {
    wake_.at = seen + half_clocks(18ull * left - 9);
  }
  time::duration half_clocks(std::uint64_t n) const noexcept {
    const std::uint32_t hz = cfg_.core_hz / active_->payload.p.cdiv;
    return time::nanoseconds(static_cast<std::int64_t>(n * 500'000'000ull / hz + 1));
  }

  bool start_next() noexcept {
    io::op_id id{};
    slot* s = q_.front(id);
    if (s == nullptr)
      return false;
    q_.pop();
    active_ = s;
    active_id_ = id;
    const detail::bsc_params& p = s->payload.p;
    const std::uint32_t cdiv = p.cdiv;
    const std::uint32_t fedl = cdiv / 16 > 1 ? cdiv / 16 : 1, redl = cdiv / 4 > 1 ? cdiv / 4 : 1;
    const std::uint32_t hz = cfg_.core_hz / cdiv;
    std::uint64_t tout = static_cast<std::uint64_t>(cfg_.stretch_bound.ns) * hz / 1'000'000'000u;
    tout = tout < 1 ? 1 : tout > 0xffff ? 0xffff : tout;
    wr(bsc_regs::div, cdiv);
    wr(bsc_regs::del, (fedl << 16) | redl);
    wr(bsc_regs::clkt, static_cast<std::uint32_t>(tout));
    wr(bsc_regs::a, p.config.address.value);
    stop_controller(); // the FIFO cleared, the status too
    // The bound: twice the bus time (START, address and 9 clocks a byte for each
    // segment, STOP), the stretch bound and the slack.
    std::uint64_t clocks = 1;
    for (std::size_t i = 0; i < p.msg.count; ++i)
      clocks += 10 + 9ull * p.msg.segments[i].bytes;
    const std::uint64_t period = (1'000'000'000ull + hz - 1) / hz;
    deadline_ = clock_->now() + time::nanoseconds(static_cast<std::int64_t>(2 * clocks * period)) +
                cfg_.stretch_bound + cfg_.slack;
    seg_ = 0;
    at_ = 0;
    chained_ = late_ = false;
    if constexpr (Interrupts)
      wake_ = {};
    start_segment();
    return true;
  }

  // Moves the active transaction on. True when it completed or moved to another segment
  // (poll() steps again); false when it waits on the bus.
  bool step() noexcept {
    // A queued segment that DLEN counts has begun; if the status read after that has no
    // DONE, no STOP came before it.
    const bool began = chained_ && !in_time_ && rd(bsc_regs::dlen) != 0;
    std::uint32_t st = rd(bsc_regs::s);
    if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
      return fail(st);
    if (chained_ &&
        (st & (bsc_regs::s_done | bsc_regs::s_ta)) == (bsc_regs::s_done | bsc_regs::s_ta)) {
      // The START was queued while the controller was already sending the STOP: it ended
      // the segment before (DONE), then took the START as a new transfer (TA), which is
      // this segment's. Not to be started again.
      ++missed_restarts_;
      chained_ = false;
      late_ = !cfg_.restart_may_become_stop_start;
      wr(bsc_regs::s, bsc_regs::s_done);
      return true;
    }
    in_time_ = in_time_ || (began && (st & bsc_regs::s_done) == 0);
    std::span<std::byte> buf = active_->buffer.bytes();
    if (!reading()) {
      while (pos_ < seg_len() && (st & bsc_regs::s_txd) != 0) {
        wr(bsc_regs::fifo, static_cast<std::uint32_t>(buf[at_ + pos_]));
        ++pos_;
        st = rd(bsc_regs::s);
      }
      if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
        return fail(st);
      if (pos_ == seg_len() && !last_segment()) {
        // Every byte is in the FIFO: queue the next segment's START once they have all
        // gone to the wire (DLEN counted them all and the FIFO is empty: a DLEN of 0 with
        // bytes still queued is the segment before, its START not yet taken), while the
        // controller is still on the last. A late segment is the transaction's last.
        if (!late_ && (st & bsc_regs::s_done) == 0 && (st & bsc_regs::s_txe) != 0 &&
            rd(bsc_regs::dlen) == 0)
          st = rd(bsc_regs::s); // all on the wire: look again just before queuing
        else if ((st & bsc_regs::s_done) == 0) {
          if constexpr (Interrupts) {
            // DLEN 0 here: the segment before is still on the wire, all of this one to go.
            const time::instant seen = clock_->now();
            const std::uint32_t left = rd(bsc_regs::dlen);
            wake_for_restart(seen, left != 0 ? left : seg_len());
          }
          return check_deadline();
        }
        if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
          return fail(st);
        if ((st & bsc_regs::s_done) != 0) {
          if (late_) // what was sent as a new transfer has ended
            return missed(at_);
          ++missed_restarts_; // it sent STOP: what follows would be a new transfer
          if (!cfg_.restart_may_become_stop_start)
            return missed(at_ + seg_len());
          wr(bsc_regs::s, bsc_regs::s_done);
          next_segment(false);
        } else {
          next_segment(true);
        }
        return true; // poll() steps again: the next segment's bytes go in now
      }
    } else {
      drain(buf);
    }
    st = rd(bsc_regs::s);
    if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
      return fail(st);
    if ((st & bsc_regs::s_done) != 0) {
      if (reading())
        drain(buf);
      // Done means every byte went: none left in the FIFO either way.
      const std::uint32_t now_st = rd(bsc_regs::s);
      const bool rest =
          reading() ? (now_st & bsc_regs::s_rxd) != 0 : (now_st & bsc_regs::s_txe) == 0;
      if (pos_ == seg_len() && last_segment() && !rest) {
        if (late_)
          return missed(at_);
        if (chained_ && !in_time_ && !cfg_.restart_may_become_stop_start) {
          ++missed_restarts_; // or not: no poll saw which
          return missed(at_);
        }
        stop_controller();
        return complete(at_ + pos_, i2c::error{});
      }
      // The controller finished before every byte moved (or left bytes behind).
      const std::uint32_t moved = at_ + pos_ - (reading() ? 0u : unsent());
      stop_controller();
      return complete(moved, i2c::error::fault);
    }
    return check_deadline();
  }

  // A repeated START was missed: fault after the `moved` bytes before it.
  bool missed(std::uint32_t moved) noexcept {
    stop_controller();
    return complete(moved, i2c::error::fault);
  }

  // The bound passed with the transaction unfinished: timeout, the controller stopped.
  bool check_deadline() noexcept {
    if (clock_->now() < deadline_)
      return false;
    ++timeouts_;
    if (reading())
      drain(active_->buffer.bytes());
    const std::uint32_t moved = at_ + (reading() ? pos_ : 0u); // writes: a lower bound
    stop_controller();
    return complete(moved, i2c::error::timeout);
  }

  // Bytes of a write segment put in the FIFO that DLEN says have not left it.
  std::uint32_t unsent() noexcept {
    const std::uint32_t left = rd(bsc_regs::dlen);
    const std::uint32_t loaded = seg_len() - (left < seg_len() ? left : seg_len());
    return pos_ > loaded ? pos_ - loaded : 0;
  }

  void drain(std::span<std::byte> buf) noexcept {
    while (pos_ < seg_len() && (rd(bsc_regs::s) & bsc_regs::s_rxd) != 0) {
      buf[at_ + pos_] = static_cast<std::byte>(rd(bsc_regs::fifo) & 0xffu);
      ++pos_;
    }
  }

  // Segment seg_ + 1 starts: as a repeated START queued behind this one (`chained`), or
  // as a new transfer after the controller sent STOP.
  void next_segment(bool chained) noexcept {
    at_ += seg_len();
    ++seg_;
    chained_ = chained;
    in_time_ = false;
    start_segment();
    if constexpr (Interrupts) {
      // Nothing polls again before a short segment's end. The one before ended half a byte
      // or more after wake_.at (wake_for_restart): the START was in time if this is sooner.
      in_time_ = wake_.at != time::instant::max() && clock_->now() - half_clocks(9) < wake_.at;
      wake_ = {};
    }
  }

  // ERR or CLKT: which byte, and which failure (see the top of this file).
  bool fail(std::uint32_t st) noexcept {
    if (reading())
      drain(active_->buffer.bytes());
    const std::uint32_t left = rd(bsc_regs::dlen);
    const bool txe = (rd(bsc_regs::s) & bsc_regs::s_txe) != 0;
    const bool clkt = (st & bsc_regs::s_clkt) != 0;
    // A segment queued behind another began when DLEN counts it (not 0), or it moved a
    // byte; otherwise the failure was in the last byte of the segment before it.
    const bool began =
        !chained_ || left != 0 || (reading() ? pos_ != 0 : pos_ == seg_len() && pos_ != 0 && txe);
    const std::uint32_t taken = seg_len() - (left < seg_len() ? left : seg_len());
    stop_controller();
    if (!began)
      return complete(at_ - 1, clkt ? i2c::error::clock_stretch_timeout : i2c::error::nack_data);
    if (clkt) // the stretch came before the byte left the FIFO
      return complete(at_ + (reading() ? pos_ : taken), i2c::error::clock_stretch_timeout);
    const std::uint32_t moved = reading() ? pos_ : taken;
    if (moved == 0) // no byte of this segment: its address
      return complete(at_, i2c::error::nack_address);
    if (reading()) // a target does not refuse a byte it sends
      return complete(at_ + moved, i2c::error::fault);
    return complete(at_ + moved - 1, i2c::error::nack_data); // the byte taken last
  }

  bool complete(std::uint32_t transferred, i2c::error e) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    q_.complete(active_id_, e == i2c::error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  B bus_;
  Clock* clock_;
  bsc_config cfg_;
  queue_type q_;
  std::array<binding, Devices> bound_{};
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{};
  [[no_unique_address]] std::conditional_t<Interrupts, detail::bsc_wake, detail::bsc_no_wake> wake_;
  std::uint8_t seg_ = 0;
  std::uint32_t at_ = 0, pos_ = 0; // the segment's offset in the buffer; its bytes moved
  bool chained_ = false;           // seg_ began as a repeated START queued behind seg_ - 1
  bool in_time_ = false;           // and it is known that no STOP came between them
  bool late_ = false;              // a STOP did, and the transaction is to be fault
  std::uint64_t missed_restarts_ = 0, timeouts_ = 0;
};

} // namespace vtr::bcm2835
