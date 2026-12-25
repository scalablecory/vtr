// A simulated I²C controller (decision 0088): targets at addresses (device register
// models), virtual time, a bounded queue, the limits of a real block (its fastest and
// slowest SCL rate, 10-bit addressing) and fault injection. It meets i2c::controller and
// passes the contract suite. Freestanding: fixed arrays, no allocation.
//
// Time is virtual: the test moves it (advance_to) and poll() does what is due. A
// transaction runs on the bus when it reaches the head of the queue: the targets see its
// START, address, bytes and STOP then, and it completes when its bus time has passed.
// Bus time: one SCL period for each START, repeated START and STOP, nine for each address
// byte (two for a 10-bit address, plus the first again after a repeated START for a 10-bit
// read) and each data byte, plus whatever the targets stretch the clock. A cancel of a
// transaction on the bus lets it finish (the contract allows either); a queued one is
// canceled with nothing sent.
//
// Faults (each applies to the next transaction to run, then clears):
//   lose_arbitration(after)  another controller wins the bus during the data byte after
//                            `after` bytes (0: during the first address byte)
//   stretch(at, ns)          the target holds SCL low `ns` before data byte `at`; past
//                            the controller's stretch bound it is clock_stretch_timeout
//   fail_next(e)             timeout (at the controller's bound), or fault or late (at
//                            once, with a STOP and no byte moved)
// and, until cleared:
//   stick_bus(clocks)        SDA is held low; the recovery (nine clocks, then STOP) frees
//                            it if `clocks` <= 9, else every transaction is bus_stuck
//   stall = true             nothing finishes; each transaction is timeout at the bound
// A NACK is the target's (target::start and target::write return false); an address
// with no target is not acknowledged.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::i2c::sim {

// A device on the bus: a register model.
//  start(read): the address was sent with this direction (a START or repeated START);
//    false leaves it unacknowledged.
//  write(byte): a data byte from the controller; false leaves it unacknowledged.
//  read(last): the next byte to send; `last` when the controller will not acknowledge it.
//  stop(): STOP (also after a failure; the model resets its transaction state).
//  stretch_ns(): how long the target holds SCL low before its next byte (0: not at all).
class target {
public:
  virtual bool start(bool read) noexcept = 0;
  virtual bool write(std::uint8_t b) noexcept = 0;
  virtual std::uint8_t read(bool last) noexcept = 0;
  virtual void stop() noexcept {}
  virtual std::uint32_t stretch_ns() noexcept { return 0; }

protected:
  target() = default;
  target(const target&) = default;
  target& operator=(const target&) = default;
  ~target() = default;
};

struct options {
  std::uint32_t min_hz = 10'000;
  std::uint32_t max_hz = 1'000'000; // fast-mode plus
  bool ten_bit = true;
  time::duration stretch_bound = time::milliseconds(25); // SMBus's tTIMEOUT
  time::duration bound = time::milliseconds(100);        // per transaction
};

struct record {
  device_config config{};
  std::uint32_t hz = 0;
  time::instant start{}, end{};
  std::uint32_t transferred = 0;
  result<void> status{};
  bool stop_sent = false;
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

template <std::size_t Targets, std::size_t Depth = 8>
class controller {
  static_assert(Targets >= 1 && Depth >= 1);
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
      if (0 > s.result) // not `s.result <`: clang reads i2c::result as a template there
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
        c_->unbind(cfg_.address);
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

  // Puts a register model at `a`; false when every place is taken or `a` has one.
  bool connect(address a, target& t) noexcept {
    for (auto& e : targets_)
      if (e.t != nullptr && e.a == a)
        return false;
    for (auto& e : targets_)
      if (e.t == nullptr) {
        e = {a, &t};
        return true;
      }
    return false;
  }
  void disconnect(address a) noexcept {
    for (auto& e : targets_)
      if (e.t != nullptr && e.a == a)
        e.t = nullptr;
  }

  [[nodiscard]] result<device> attach(const device_config& cfg) noexcept {
    if (auto r = check_config(cfg); !r)
      return std::unexpected(r.error());
    if ((cfg.address.ten_bit && !opts_.ten_bit) || cfg.max_hz < opts_.min_hz)
      return std::unexpected(error::unsupported);
    for (const auto& b : bound_)
      if (b.used && b.a == cfg.address)
        return std::unexpected(error::in_use);
    for (auto& b : bound_)
      if (!b.used) {
        b = {cfg.address, true};
        const std::uint32_t hz = cfg.max_hz < opts_.max_hz ? cfg.max_hz : opts_.max_hz;
        return device(this, cfg, hz);
      }
    return std::unexpected(error::no_buffer_space);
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
        if (now_ < active_end_)
          break;
        end_active();
        any = true;
        continue;
      }
      if (queued_ == 0)
        break;
      start(*lookup(queue_[head_]));
      any = true;
    }
    return any;
  }
  [[nodiscard]] time::instant now() const noexcept { return now_; }
  void advance_to(time::instant t) noexcept {
    if (t > now_)
      now_ = t;
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    for (std::size_t i = 0; i < queued_; ++i)
      if (const slot* s = lookup(queue_[(head_ + i) % Depth]); s != nullptr && s->payload.cancel)
        return now_;
    if (active_ != nullptr)
      return active_end_;
    return queued_ == 0 ? time::instant::max() : now_;
  }

  // --- faults and observation -----------------------------------------------------------
  void lose_arbitration(std::uint32_t after_bytes) noexcept {
    arb_armed_ = true;
    arb_after_ = after_bytes;
  }
  void stretch(std::uint32_t at_byte, time::duration d) noexcept {
    stretch_armed_ = true;
    stretch_at_ = at_byte;
    stretch_ = d;
  }
  void fail_next(error e) noexcept {
    fail_armed_ = true;
    fail_ = e;
  }
  void stick_bus(std::uint32_t clocks_to_free) noexcept {
    stuck_ = true;
    stuck_clocks_ = clocks_to_free;
  }
  void unstick_bus() noexcept { stuck_ = false; }
  bool stall = false;

  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }
  [[nodiscard]] std::uint64_t transactions() const noexcept { return count_; }
  [[nodiscard]] std::uint64_t recoveries() const noexcept { return recoveries_; }
  [[nodiscard]] const record& last(std::size_t n = 0) const noexcept {
    return log_[(count_ - 1 - n) % log_size];
  }

private:
  struct target_entry {
    address a{};
    target* t = nullptr;
  };
  struct binding {
    address a{};
    bool used = false;
  };
  void unbind(address a) noexcept {
    for (auto& b : bound_)
      if (b.used && b.a == a)
        b.used = false;
  }
  target* find(address a) noexcept {
    for (auto& e : targets_)
      if (e.t != nullptr && e.a == a)
        return e.t;
    return nullptr;
  }

  io::result<bool> submit(slot& s, const detail::params& p) noexcept {
    if (!check(s.buffer.size(), p.msg))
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

  // Runs the whole transaction on the bus now; it completes when its time has passed.
  void start(slot& s) noexcept {
    active_id_ = queue_[head_];
    head_ = (head_ + 1) % Depth;
    --queued_;
    active_ = &s;
    active_start_ = now_;
    const detail::params& p = s.payload.p;
    const std::int64_t period = (1'000'000'000ll + p.hz - 1) / p.hz;
    std::int64_t t = 0; // ns of bus time
    std::uint32_t moved = 0;
    error e{};
    bool failed = false, stop = true;
    const bool arb = std::exchange(arb_armed_, false);
    const bool str = std::exchange(stretch_armed_, false);
    const bool fail = std::exchange(fail_armed_, false);
    auto end_with = [&](error x) noexcept {
      e = x;
      failed = true;
    };

    if (stuck_) {
      t += 10 * period; // nine clocks and a STOP
      if (stuck_clocks_ <= 9) {
        stuck_ = false;
        ++recoveries_;
      } else {
        end_with(error::bus_stuck);
        stop = false;
      }
    }
    if (!failed && (stall || fail)) {
      end_with(stall ? error::timeout : fail_);
      stop = e != error::timeout;
      t = e == error::timeout ? opts_.bound.ns : t;
    }
    target* tg = failed ? nullptr : find(p.config.address);
    std::span<std::byte> buf = s.buffer.bytes();
    std::uint32_t at = 0;
    for (std::size_t i = 0; i < p.msg.count && !failed; ++i) {
      const segment& seg = p.msg.segments[i];
      const bool read = seg.kind == segment_kind::read;
      t += period; // START or repeated START
      const std::uint32_t addr_bytes = p.config.address.ten_bit ? (read && i > 0 ? 3u : 2u) : 1u;
      t += 9 * period * addr_bytes;
      if (arb && arb_after_ == moved && moved == 0 && i == 0) {
        end_with(error::arbitration_lost);
        stop = false;
        break;
      }
      if (tg == nullptr || !tg->start(read)) {
        end_with(error::nack_address);
        break;
      }
      for (std::uint32_t b = 0; b < seg.bytes; ++b) {
        if (arb && arb_after_ == moved && moved > 0) {
          end_with(error::arbitration_lost);
          stop = false;
          break;
        }
        std::int64_t hold = tg->stretch_ns();
        if (str && stretch_at_ == moved)
          hold += stretch_.ns;
        if (hold > opts_.stretch_bound.ns) {
          t += opts_.stretch_bound.ns;
          end_with(error::clock_stretch_timeout);
          break;
        }
        t += hold + 9 * period;
        if (read) {
          buf[at + b] = static_cast<std::byte>(tg->read(b + 1 == seg.bytes));
        } else if (!tg->write(static_cast<std::uint8_t>(buf[at + b]))) {
          end_with(error::nack_data);
          break;
        }
        ++moved;
      }
      at += seg.bytes;
    }
    if (stop)
      t += period; // STOP
    if (tg != nullptr)
      tg->stop();
    s.payload.transferred = moved;
    active_result_ = failed ? -static_cast<std::int64_t>(e) : 0;
    active_stop_ = stop;
    active_end_ = now_ + time::nanoseconds(t);
  }

  void end_active() noexcept {
    slot& s = *active_;
    const detail::params& p = s.payload.p;
    record& r = log_[count_ % log_size];
    r = {p.config, p.hz, active_start_, now_, s.payload.transferred, {}, active_stop_};
    if (active_result_ < 0)
      r.status = std::unexpected(static_cast<error>(-active_result_));
    ++count_;
    active_ = nullptr;
    if (auto h = table_.complete(active_id_, active_result_))
      h.resume();
  }

  options opts_;
  table_type table_;
  std::array<io::op_id, Depth> queue_{};
  std::size_t head_ = 0, queued_ = 0;
  std::array<target_entry, Targets> targets_{};
  std::array<binding, Targets + 8> bound_{};
  time::instant now_{};
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant active_start_{}, active_end_{};
  std::int64_t active_result_ = 0;
  bool active_stop_ = true;
  bool arb_armed_ = false, stretch_armed_ = false, fail_armed_ = false;
  std::uint32_t arb_after_ = 0, stretch_at_ = 0;
  time::duration stretch_{};
  error fail_ = error::fault;
  bool stuck_ = false;
  std::uint32_t stuck_clocks_ = 0;
  std::uint64_t recoveries_ = 0;
  std::array<record, log_size> log_{};
  std::uint64_t count_ = 0;
};

} // namespace vtr::i2c::sim
