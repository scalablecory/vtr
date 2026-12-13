// A simulated SPI controller (decision 0088): ChipSelects chip selects with byte-level
// targets (device register models), virtual time, a bounded queue, the limits of a real
// block (clock divider, word sizes, modes, bit order, duplex, chip-select polarity) and
// fault injection. It meets spi::controller and passes the contract suite. Freestanding:
// fixed arrays, no allocation.
//
// Time is virtual: the test moves it (advance_to) and poll() does what is due. A
// transaction starts when it reaches the head of the queue and its chip select has been
// idle long enough, and ends cs_setup + its words + cs_hold later, when its words reach
// the target (word by word, in order) and it completes. A word takes word_bits clock
// periods at the rate the divider gives: source_hz / d for the smallest integer d in
// [min_divider, max_divider] with source_hz / d <= max_hz.
//
// The target sees wire words: the bits in the order they were on the wire, the first as
// the most significant of word_bits. With bit_order::lsb_first the controller reverses
// each word on its way out and in, so a target reading wire words sees what a device
// would. A chip select with no target reads all ones (MISO pulled up).
//
// Faults:
//   fail_next(e, after)  the next transaction to start moves `after` bytes and fails with
//                        e: fault at once, timeout when the controller's bound expires
//   stall = true         every transaction stops moving; each fails with timeout when
//                        the bound expires (the controller's wait on its FIFO is bounded)
//   stick_miso(level)    MISO is held at 0 or 1 whatever the target says; unstick_miso()
//   cancel_finishes      a cancel of a transaction in progress lets it finish (the other
//                        behaviour the contract allows); by default it stops at a word
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/time/time.hpp>

namespace vtr::spi::sim {

// A device on the bus: a register model. exchange() takes the word on MOSI and returns
// the one for MISO, both as wire words. select() comes before a transaction's first word
// and deselect() after its last.
class target {
public:
  virtual void select(const device_config&, std::uint32_t /*hz*/) noexcept {}
  virtual std::uint32_t exchange(std::uint32_t mosi) noexcept = 0;
  virtual void deselect() noexcept {}

protected:
  target() = default;
  target(const target&) = default;
  target& operator=(const target&) = default;
  ~target() = default;
};

constexpr std::uint32_t reverse_bits(std::uint32_t v, std::uint8_t bits) noexcept {
  std::uint32_t r = 0;
  for (std::uint8_t i = 0; i < bits; ++i)
    r |= ((v >> i) & 1u) << (bits - 1 - i);
  return r;
}
// A buffer word as it goes on the wire, and back (the same mapping both ways).
constexpr std::uint32_t to_wire(std::uint32_t v, const device_config& c) noexcept {
  v &= word_mask(c.word_bits);
  return c.order == bit_order::msb_first ? v : reverse_bits(v, c.word_bits);
}

struct options {
  std::uint32_t source_hz = 250'000'000;
  std::uint32_t min_divider = 2;
  std::uint32_t max_divider = 65536;
  std::uint8_t min_word_bits = 4;
  std::uint8_t max_word_bits = 32;
  std::uint8_t modes = 0xf; // bit m: mode m supported
  bool lsb_first = true;
  bool half_duplex = true;
  bool cs_active_high = true;
  time::duration bound = time::milliseconds(100); // per transaction
};

// What the controller did, for tests: the last `log_size` transactions to end.
struct record {
  device_config config{};
  std::uint32_t hz = 0;
  time::instant start{}, end{};
  std::uint32_t transferred = 0;
  result<void> status{};
};

namespace detail {
struct params {
  device_config config{};
  std::uint32_t hz = 0;
  message msg{};
};
struct payload {
  params p{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

template <std::uint32_t ChipSelects, std::size_t Depth = 8>
class controller {
  static_assert(ChipSelects >= 1 && Depth >= 1);
  using table_type = io::op_table<detail::payload, Depth>;
  using slot = typename table_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;
  static constexpr std::size_t log_size = 16;

  struct transfer_ops {
    using backend_type = controller;
    using table_type = controller::table_type;
    using params_type = detail::params;
    using result_type = completion;
    static table_type& table(controller& c) noexcept { return c.table_; }
    static io::result<bool> submit(controller& c, slot& s, const params_type& p) noexcept {
      return c.submit(s, p);
    }
    static void cancel(controller&, slot& s) noexcept { s.payload.cancel = true; }
    static result_type finish(controller&, slot& s) noexcept {
      result<void> st{};
      if (0 > s.result) // not `s.result <`: clang reads spi::result as a template there
        st = std::unexpected(static_cast<error>(-s.result));
      return {st, s.payload.transferred, std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e == io::error::no_buffer_space ? error::no_buffer_space
                              : e == io::error::canceled      ? error::canceled
                                                              : error::invalid_argument),
              0, std::move(l)};
    }
  };

  class device {
  public:
    device() noexcept = default;
    device(device&& o) noexcept : c_(std::exchange(o.c_, nullptr)), cfg_(o.cfg_), hz_(o.hz_) {}
    device& operator=(device&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
        cfg_ = o.cfg_;
        hz_ = o.hz_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease l, const message& m,
                                            io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::params{cfg_, hz_, m}, t};
    }
    [[nodiscard]] const device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept { return hz_; }

  private:
    friend class controller;
    device(controller* c, const device_config& cfg, std::uint32_t hz) noexcept
        : c_(c), cfg_(cfg), hz_(hz) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->bound_[cfg_.chip_select] = false;
      c_ = nullptr;
    }
    controller* c_ = nullptr;
    device_config cfg_{};
    std::uint32_t hz_ = 0;
  };
  using device_type = device;

  explicit controller(const options& o = {}) noexcept : opts_(o) {}
  controller(const controller&) = delete;
  controller& operator=(const controller&) = delete;

  // Puts a register model on chip select cs (nullptr: none).
  void connect(std::uint32_t cs, target* t) noexcept {
    if (cs < ChipSelects)
      targets_[cs] = t;
  }

  [[nodiscard]] result<device> attach(const device_config& cfg) noexcept {
    if (auto r = check_config(cfg); !r)
      return std::unexpected(r.error());
    if (cfg.chip_select >= ChipSelects)
      return std::unexpected(error::invalid_argument);
    if (cfg.word_bits < opts_.min_word_bits || cfg.word_bits > opts_.max_word_bits ||
        ((opts_.modes >> static_cast<unsigned>(cfg.mode)) & 1u) == 0 ||
        (cfg.order == bit_order::lsb_first && !opts_.lsb_first) ||
        (cfg.duplex == duplex::half && !opts_.half_duplex) ||
        (cfg.cs == cs_polarity::active_high && !opts_.cs_active_high))
      return std::unexpected(error::unsupported);
    const std::uint32_t hz = rate_for(cfg.max_hz);
    if (hz == 0)
      return std::unexpected(error::unsupported);
    if (bound_[cfg.chip_select])
      return std::unexpected(error::in_use);
    bound_[cfg.chip_select] = true;
    return device(this, cfg, hz);
  }

  // The fastest rate at or below max_hz, or 0 when the largest divider is still too fast.
  [[nodiscard]] std::uint32_t rate_for(std::uint32_t max_hz) const noexcept {
    if (max_hz == 0)
      return 0;
    std::uint64_t d = (std::uint64_t{opts_.source_hz} + max_hz - 1) / max_hz;
    if (d < opts_.min_divider)
      d = opts_.min_divider;
    if (d > opts_.max_divider)
      return 0;
    return static_cast<std::uint32_t>(opts_.source_hz / d);
  }

  // --- io::event_source and virtual time ------------------------------------------------
  bool poll() noexcept {
    bool any = false;
    for (;;) {
      if (complete_canceled_queued()) {
        any = true;
        continue;
      }
      if (active_ != nullptr) {
        if (active_->payload.cancel && !cancel_finishes && now_ < active_end_) {
          end_active(true);
          any = true;
          continue;
        }
        if (now_ < active_end_)
          break;
        end_active(false);
        any = true;
        continue;
      }
      if (queued_ == 0 || start_time(*queue_head()) > now_)
        break;
      start(*queue_head());
      any = true;
    }
    return any;
  }
  [[nodiscard]] time::instant now() const noexcept { return now_; }
  void advance_to(time::instant t) noexcept {
    if (t > now_)
      now_ = t;
  }
  // When poll() next has something to do (instant::max() when nothing is pending).
  [[nodiscard]] time::instant next_due() const noexcept {
    for (std::size_t i = 0; i < queued_; ++i)
      if (const slot* s = lookup(queue_[i]); s != nullptr && s->payload.cancel)
        return now_;
    if (active_ != nullptr)
      return active_->payload.cancel && !cancel_finishes ? now_ : active_end_;
    if (queued_ == 0)
      return time::instant::max();
    return start_time(*queue_head());
  }

  // --- faults and observation -----------------------------------------------------------
  void fail_next(error e, std::uint32_t after_bytes = 0) noexcept {
    fail_ = e;
    fail_after_ = after_bytes;
    fail_armed_ = true;
  }
  bool stall = false;
  bool cancel_finishes = false;
  void stick_miso(bool level) noexcept {
    miso_stuck_ = true;
    miso_level_ = level;
  }
  void unstick_miso() noexcept { miso_stuck_ = false; }

  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }
  [[nodiscard]] std::uint64_t transactions() const noexcept { return count_; }
  // The n-th most recent transaction to end (0: the last); n < min(log_size, count).
  [[nodiscard]] const record& last(std::size_t n = 0) const noexcept {
    return log_[(count_ - 1 - n) % log_size];
  }
  [[nodiscard]] bool selected(std::uint32_t cs) const noexcept {
    return active_ != nullptr && active_->payload.p.config.chip_select == cs;
  }

private:
  io::result<bool> submit(slot& s, const detail::params& p) noexcept {
    if (!check(p.config, s.buffer.size(), p.msg))
      return std::unexpected(io::error::invalid_argument);
    s.payload.p = p;
    queue_[(head_ + queued_) % Depth] = table_.id_of(s);
    ++queued_;
    return false;
  }
  slot* lookup(io::op_id id) noexcept { return table_.lookup(id); }
  const slot* lookup(io::op_id id) const noexcept {
    return const_cast<table_type&>(table_).lookup(id);
  }
  slot* queue_head() noexcept { return lookup(queue_[head_]); }
  const slot* queue_head() const noexcept { return lookup(queue_[head_]); }
  void pop_head() noexcept {
    head_ = (head_ + 1) % Depth;
    --queued_;
  }

  // Completes the first queued transaction that was canceled before it started.
  bool complete_canceled_queued() noexcept {
    for (std::size_t i = 0; i < queued_; ++i) {
      const std::size_t at = (head_ + i) % Depth;
      slot* s = lookup(queue_[at]);
      if (s == nullptr || !s->payload.cancel)
        continue;
      const io::op_id id = queue_[at];
      for (std::size_t k = i; k + 1 < queued_; ++k)
        queue_[(head_ + k) % Depth] = queue_[(head_ + k + 1) % Depth];
      --queued_;
      s->payload.transferred = 0;
      if (auto h = table_.complete(id, -static_cast<std::int64_t>(error::canceled)))
        h.resume();
      return true;
    }
    return false;
  }

  [[nodiscard]] time::instant start_time(const slot& s) const noexcept {
    const device_config& c = s.payload.p.config;
    time::instant t = now_;
    if (c.chip_select == last_cs_ && have_last_) {
      const time::instant idle = last_release_ + time::nanoseconds(c.cs_idle_ns);
      if (idle > t)
        t = idle;
    }
    return t;
  }
  [[nodiscard]] static std::int64_t word_ns(const detail::params& p) noexcept {
    return static_cast<std::int64_t>(
        (std::uint64_t{p.config.word_bits} * 1'000'000'000ull + p.hz - 1) / p.hz);
  }

  void start(slot& s) noexcept {
    active_id_ = queue_[head_];
    pop_head();
    active_ = &s;
    s.payload.transferred = 0;
    const detail::params& p = s.payload.p;
    active_start_ = now_;
    data_start_ = now_ + time::nanoseconds(p.config.cs_setup_ns);
    const std::uint64_t words = s.buffer.size() / word_bytes(p.config.word_bits);
    if (fail_armed_ || stall) {
      fail_now_ = stall ? error::timeout : fail_;
      fail_bytes_ = stall ? 0 : fail_after_;
      if (fail_bytes_ > s.buffer.size())
        fail_bytes_ = s.buffer.size();
      fail_armed_ = false;
      failing_ = true;
      active_end_ =
          fail_now_ == error::timeout
              ? now_ + opts_.bound
              : data_start_ +
                    time::nanoseconds(word_ns(p) * (fail_bytes_ / word_bytes(p.config.word_bits)));
    } else {
      failing_ = false;
      active_end_ = data_start_ + time::nanoseconds(word_ns(p) * static_cast<std::int64_t>(words)) +
                    time::nanoseconds(p.config.cs_hold_ns);
    }
    if (target* t = targets_[p.config.chip_select])
      t->select(p.config, p.hz);
  }

  // Moves the first `words` words of the transaction through the target.
  void move_words(slot& s, std::uint64_t words) noexcept {
    const detail::params& p = s.payload.p;
    const std::uint8_t bits = p.config.word_bits;
    const std::uint32_t wb = word_bytes(bits);
    target* t = targets_[p.config.chip_select];
    std::span<std::byte> buf = s.buffer.bytes();
    std::uint32_t at = 0; // byte offset of the segment
    std::uint64_t done = 0;
    for (std::size_t i = 0; i < p.msg.count && done < words; ++i) {
      const segment& seg = p.msg.segments[i];
      const std::span<std::byte> run = buf.subspan(at, seg.bytes);
      for (std::uint32_t w = 0; w < seg.bytes / wb && done < words; ++w, ++done) {
        const std::uint32_t out =
            seg.kind == segment_kind::read ? p.config.fill : load_word(run, w, bits);
        std::uint32_t in = t ? t->exchange(to_wire(out, p.config)) : word_mask(bits);
        if (miso_stuck_)
          in = miso_level_ ? word_mask(bits) : 0;
        if (seg.kind != segment_kind::write)
          store_word(run, w, bits, to_wire(in, p.config));
      }
      at += seg.bytes;
    }
    s.payload.transferred = static_cast<std::uint32_t>(done * wb);
  }

  void end_active(bool canceled) noexcept {
    slot& s = *active_;
    const detail::params& p = s.payload.p;
    const std::uint32_t wb = word_bytes(p.config.word_bits);
    std::int64_t res = 0;
    if (canceled) {
      const std::int64_t elapsed = (now_ - data_start_).ns;
      std::uint64_t words = elapsed <= 0 ? 0 : static_cast<std::uint64_t>(elapsed / word_ns(p));
      std::uint64_t limit = (failing_ ? fail_bytes_ : s.buffer.size()) / wb;
      move_words(s, words < limit ? words : limit);
      res = -static_cast<std::int64_t>(error::canceled);
    } else if (failing_) {
      move_words(s, fail_bytes_ / wb);
      res = -static_cast<std::int64_t>(fail_now_);
    } else {
      move_words(s, s.buffer.size() / wb);
    }
    if (target* t = targets_[p.config.chip_select])
      t->deselect();
    record& r = log_[count_ % log_size];
    r = {p.config, p.hz, active_start_, now_, s.payload.transferred, {}};
    if (res < 0)
      r.status = std::unexpected(static_cast<error>(-res));
    ++count_;
    have_last_ = true;
    last_cs_ = p.config.chip_select;
    last_release_ = now_;
    active_ = nullptr;
    failing_ = false;
    if (auto h = table_.complete(active_id_, res))
      h.resume();
  }

  options opts_;
  table_type table_;
  std::array<io::op_id, Depth> queue_{};
  std::size_t head_ = 0, queued_ = 0;
  std::array<target*, ChipSelects> targets_{};
  std::array<bool, ChipSelects> bound_{};
  time::instant now_{};
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant active_start_{}, data_start_{}, active_end_{};
  bool have_last_ = false;
  std::uint32_t last_cs_ = 0;
  time::instant last_release_{};
  bool fail_armed_ = false, failing_ = false;
  error fail_ = error::fault, fail_now_ = error::fault;
  std::uint32_t fail_after_ = 0, fail_bytes_ = 0;
  bool miso_stuck_ = false, miso_level_ = false;
  std::array<record, log_size> log_{};
  std::uint64_t count_ = 0;
};

} // namespace vtr::spi::sim
