// A simulated I²S controller (decision 0088): one port, virtual time, the frame clock of a
// real block (a bit clock divided from a source clock), a sink that hears what is played
// and a source that produces what is captured, and fault injection. It meets
// i2s::controller and passes the contract suite. Freestanding: fixed arrays, no
// allocation.
//
// Time is virtual: the test moves it (advance_to) and poll() does what is due. The bit
// clock is source_hz / d for the integer d that brings the frame rate nearest the one
// asked for (frame_rate() reports it); a frame lasts channels * slot_bits bit clocks. A
// write that reaches the head of the transmit queue starts at the frame after the
// previous write's last, or at the first frame boundary after it was queued if the queue
// had run dry (the frames between are silence, counted, and the write's completion says
// discontinuity). Its frames reach the sink when it completes. Capture is the same with
// the source: a read starts at the next frame to arrive, the frames that arrived with no
// read queued are taken from the source and dropped (counted, discontinuity).
//
// Faults:
//   fail_next(e)   the next operation to start fails: fault at once, timeout when the
//                  controller's bound expires
//   no_clock       in the target role, no bit clock comes: every operation that starts
//                  fails with timeout at the bound (in the controller role it is ignored)
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/i2s/i2s.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::i2s::sim {

// What the far end hears: each played frame's samples (sign-extended), and runs of silence.
class sink {
public:
  virtual void frame(std::span<const std::int32_t> samples) noexcept = 0;
  virtual void silence(std::uint64_t /*frames*/) noexcept {}

protected:
  sink() = default;
  sink(const sink&) = default;
  sink& operator=(const sink&) = default;
  ~sink() = default;
};

// What the far end sends: each frame's samples, in order, captured or dropped.
class source {
public:
  virtual void frame(std::span<std::int32_t> samples) noexcept = 0;

protected:
  source() = default;
  source(const source&) = default;
  source& operator=(const source&) = default;
  ~source() = default;
};

struct options {
  std::uint32_t source_hz = 24'576'000; // 512 x 48 kHz
  std::uint32_t min_rate = 8'000;
  std::uint32_t max_rate = 192'000;
  std::uint8_t formats = 0x1f; // bit f: format f supported
  bool target_role = true;
  time::duration bound = time::milliseconds(100); // per operation, past its expected end
};

struct stats {
  std::uint64_t frames_played = 0, frames_captured = 0;
  std::uint64_t underruns = 0, silence_frames = 0; // gaps in the transmit stream
  std::uint64_t overruns = 0, dropped_frames = 0;  // frames captured with no read
};

namespace detail {
struct params {
  bool read = false;
  std::uint32_t frames = 0; // reads
};
struct payload {
  params p{};
  bool cancel = false;
  bool stopped = false;          // stop() ended it; poll() completes it
  std::uint64_t stop_frames = 0; // what it had moved then
  bool discontinuity = false;
  std::uint32_t transferred = 0;
  time::instant queued{};
};
} // namespace detail

template <std::size_t Depth = 8>
class controller {
  static_assert(Depth >= 2);
  using table_type = io::op_table<detail::payload, Depth>;
  using slot = typename table_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;

  struct ops {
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
      if (0 > s.result) // not `s.result <`: clang reads i2s::result as a template there
        st = std::unexpected(static_cast<error>(-s.result));
      return {st, s.payload.transferred, s.payload.discontinuity, std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e == io::error::no_buffer_space ? error::no_buffer_space
                              : e == io::error::canceled      ? error::canceled
                              : e == io::error::closed        ? error::stopped
                                                              : error::invalid_argument),
              0, false, std::move(l)};
    }
  };

  class port {
  public:
    port() noexcept = default;
    port(port&& o) noexcept : c_(std::exchange(o.c_, nullptr)) {}
    port& operator=(port&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
      }
      return *this;
    }
    port(const port&) = delete;
    port& operator=(const port&) = delete;
    ~port() { reset(); }

    io::slot_awaiter<ops> write(vtr::lease l, io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::params{false, 0}, t};
    }
    io::slot_awaiter<ops> read(vtr::lease l, std::uint32_t frames,
                               io::cancel_token t = {}) noexcept {
      return {*c_, std::move(l), detail::params{true, frames}, t};
    }
    [[nodiscard]] const stream_config& config() const noexcept { return c_->cfg_; }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return c_->rate_; }
    void stop() noexcept { c_->stop_stream(); }
    [[nodiscard]] const sim::stats& stats() const noexcept { return c_->stats_; }

  private:
    friend class controller;
    explicit port(controller* c) noexcept : c_(c) {}
    void reset() noexcept {
      if (c_ != nullptr) {
        c_->stop_stream();
        c_->open_ = false;
      }
      c_ = nullptr;
    }
    controller* c_ = nullptr;
  };
  using port_type = port;

  explicit controller(const options& o = {}) noexcept : opts_(o) {}
  controller(const controller&) = delete;
  controller& operator=(const controller&) = delete;

  void connect(sink* s, source* src) noexcept {
    sink_ = s;
    source_ = src;
  }

  [[nodiscard]] result<port> open(const stream_config& c) noexcept {
    if (auto r = check_config(c); !r)
      return std::unexpected(r.error());
    if (((opts_.formats >> static_cast<unsigned>(c.format)) & 1u) == 0 ||
        (c.role == role::target && !opts_.target_role) || c.frame_rate < opts_.min_rate ||
        c.frame_rate > opts_.max_rate)
      return std::unexpected(error::unsupported);
    const std::uint64_t bits_per_frame = std::uint64_t{c.channels} * slot_bits(c);
    std::uint64_t d =
        (opts_.source_hz + c.frame_rate * bits_per_frame / 2) / (c.frame_rate * bits_per_frame);
    if (d == 0)
      return std::unexpected(error::unsupported);
    if (open_)
      return std::unexpected(error::in_use);
    open_ = true;
    cfg_ = c;
    rate_ = static_cast<std::uint32_t>(opts_.source_hz / (d * bits_per_frame));
    bclk_hz_ = static_cast<std::uint32_t>(opts_.source_hz / d);
    bits_per_frame_ = static_cast<std::uint32_t>(bits_per_frame);
    tx_ = {};
    rx_ = {};
    return port(this);
  }

  // --- io::event_source and virtual time ------------------------------------------------
  bool poll() noexcept {
    bool any = false;
    while (step(tx_) || step(rx_))
      any = true;
    return any;
  }
  [[nodiscard]] time::instant now() const noexcept { return now_; }
  void advance_to(time::instant t) noexcept {
    if (t > now_)
      now_ = t;
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    const time::instant a = due(tx_), b = due(rx_);
    return a < b ? a : b;
  }
  // The time frame `n` of a stream started at `t0` begins.
  [[nodiscard]] time::instant frame_time(time::instant t0, std::uint64_t n) const noexcept {
    return t0 + time::nanoseconds(static_cast<std::int64_t>(n * std::uint64_t{bits_per_frame_} *
                                                            1'000'000'000ull / bclk_hz_));
  }

  // --- faults and observation -----------------------------------------------------------
  void fail_next(error e) noexcept {
    fail_armed_ = true;
    fail_ = e;
  }
  bool no_clock = false;
  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }
  [[nodiscard]] const sim::stats& counters() const noexcept { return stats_; }
  [[nodiscard]] std::uint32_t bit_clock_hz() const noexcept { return bclk_hz_; }

private:
  // One direction's stream: a FIFO of operations, the one in progress, and the frame
  // clock (frames are counted from `origin`, so frame boundaries never drift).
  struct stream {
    bool read = false;
    std::array<io::op_id, Depth> queue{};
    std::size_t head = 0, queued = 0;
    bool active = false;
    io::op_id active_id{};
    time::instant start{}, end{};
    std::uint64_t start_frame = 0, frames = 0;
    bool failing = false;
    error fail = error::fault;
    bool running = false;
    time::instant origin{};
    std::uint64_t next_frame = 0; // the first frame not yet played or captured
  };

  slot* lookup(io::op_id id) noexcept { return table_.lookup(id); }
  const slot* lookup(io::op_id id) const noexcept {
    return const_cast<table_type&>(table_).lookup(id);
  }

  io::result<bool> submit(slot& s, const detail::params& p) noexcept {
    if (!open_)
      return std::unexpected(io::error::closed);
    const bool ok = p.read ? check_read(cfg_, p.frames, s.buffer.tailroom()).has_value()
                           : check_write(cfg_, s.buffer.size()).has_value();
    if (!ok)
      return std::unexpected(io::error::invalid_argument);
    s.payload.p = p;
    s.payload.queued = now_;
    stream& st = p.read ? rx_ : tx_;
    st.read = p.read;
    st.queue[(st.head + st.queued) % Depth] = table_.id_of(s);
    ++st.queued;
    return false;
  }

  [[nodiscard]] time::instant due(const stream& st) const noexcept {
    for (std::size_t i = 0; i < st.queued; ++i)
      if (const slot* s = lookup(st.queue[(st.head + i) % Depth]);
          s && (s->payload.cancel || s->payload.stopped))
        return now_;
    if (st.active)
      return st.end;
    return st.queued != 0 ? now_ : time::instant::max();
  }

  // Does one thing that is due on `st`; false when nothing is.
  bool step(stream& st) noexcept {
    if (st.active) {
      slot& s = *lookup(st.active_id);
      if (s.payload.stopped) {
        finish_active(st, s, s.payload.stop_frames, std::unexpected(error::stopped));
        return true;
      }
    }
    // A queued operation stopped, or canceled before it started.
    const std::size_t skip = st.active ? 1 : 0;
    for (std::size_t i = skip; i < st.queued; ++i) {
      const std::size_t at = (st.head + i) % Depth;
      slot* s = lookup(st.queue[at]);
      if (s == nullptr || !(s->payload.cancel || s->payload.stopped))
        continue;
      const io::op_id id = st.queue[at];
      for (std::size_t k = i; k + 1 < st.queued; ++k)
        st.queue[(st.head + k) % Depth] = st.queue[(st.head + k + 1) % Depth];
      --st.queued;
      complete(id, s->payload.stopped ? error::stopped : error::canceled, 0);
      return true;
    }
    if (st.active) {
      slot& s = *lookup(st.active_id);
      if (s.payload.cancel && now_ < st.end) {
        const std::uint64_t done = frames_by(st, now_);
        finish_active(st, s, st.failing ? 0 : done, std::unexpected(error::canceled));
        return true;
      }
      if (now_ < st.end)
        return false;
      if (st.failing)
        finish_active(st, s, 0, std::unexpected(st.fail));
      else
        finish_active(st, s, st.frames, {});
      return true;
    }
    if (st.queued == 0)
      return false;
    begin(st, *lookup(st.queue[st.head]));
    return true;
  }

  // Frames of the active operation completed by time t.
  [[nodiscard]] std::uint64_t frames_by(const stream& st, time::instant t) const noexcept {
    std::uint64_t n = 0;
    while (n < st.frames && frame_time(st.origin, st.start_frame + n + 1) <= t)
      ++n;
    return n;
  }
  // The first frame boundary at or after t.
  [[nodiscard]] std::uint64_t frame_at(const stream& st, time::instant t) const noexcept {
    if (t <= st.origin)
      return 0;
    const std::uint64_t ns = static_cast<std::uint64_t>((t - st.origin).ns);
    const std::uint64_t per = std::uint64_t{bits_per_frame_} * 1'000'000'000ull;
    std::uint64_t n = ns * bclk_hz_ / per;
    while (frame_time(st.origin, n) < t)
      ++n;
    return n;
  }

  void begin(stream& st, slot& s) noexcept {
    st.active = true;
    st.active_id = st.queue[st.head];
    const std::uint32_t fb = frame_bytes(cfg_);
    st.frames = st.read ? s.payload.p.frames : s.buffer.size() / fb;
    s.payload.discontinuity = false;
    if (!st.running) {
      st.running = true;
      st.origin = s.payload.queued;
      st.next_frame = 0;
    }
    std::uint64_t first = frame_at(st, s.payload.queued);
    if (first < st.next_frame)
      first = st.next_frame;
    if (first > st.next_frame) { // a gap: silence played, or frames dropped
      const std::uint64_t gap = first - st.next_frame;
      s.payload.discontinuity = true;
      if (st.read) {
        ++stats_.overruns;
        stats_.dropped_frames += gap;
        std::array<std::int32_t, 16> drop{};
        for (std::uint64_t i = 0; i < gap; ++i)
          if (source_ != nullptr)
            source_->frame(std::span(drop.data(), cfg_.channels));
      } else {
        ++stats_.underruns;
        stats_.silence_frames += gap;
        if (sink_ != nullptr)
          sink_->silence(gap);
      }
    }
    st.start_frame = first;
    st.start = frame_time(st.origin, first);
    st.end = frame_time(st.origin, first + st.frames);
    st.failing = false;
    if (fail_armed_ || (no_clock && cfg_.role == role::target)) {
      st.failing = true;
      st.fail = fail_armed_ ? fail_ : error::timeout;
      fail_armed_ = false;
      st.end = st.fail == error::timeout ? st.end + opts_.bound : st.start;
    }
  }

  // Moves the first `n` frames of the active operation, completes it with `e` (none:
  // success), and frees the stream for the next.
  void finish_active(stream& st, slot& s, std::uint64_t n, result<void> e) noexcept {
    const std::uint32_t fb = frame_bytes(cfg_);
    std::array<std::int32_t, 16> f{};
    const std::span<std::int32_t> frame(f.data(), cfg_.channels);
    if (st.read) {
      std::span<std::byte> out = s.buffer.spare();
      for (std::uint64_t i = 0; i < n; ++i) {
        if (source_ != nullptr)
          source_->frame(frame);
        for (std::uint32_t c = 0; c < cfg_.channels; ++c)
          store_sample(out, static_cast<std::uint32_t>(i * cfg_.channels + c), cfg_.sample_bits,
                       f[c]);
      }
      s.buffer.commit(static_cast<std::uint32_t>(n * fb));
      stats_.frames_captured += n;
    } else {
      std::span<const std::byte> in = s.buffer.bytes();
      for (std::uint64_t i = 0; i < n; ++i) {
        for (std::uint32_t c = 0; c < cfg_.channels; ++c)
          f[c] =
              load_sample(in, static_cast<std::uint32_t>(i * cfg_.channels + c), cfg_.sample_bits);
        if (sink_ != nullptr)
          sink_->frame(frame);
      }
      stats_.frames_played += n;
    }
    // A failure leaves the stream at its frame; a cancel moves it on by what was moved.
    st.next_frame = st.start_frame + (e ? st.frames : n);
    if (!e && e.error() != error::canceled)
      st.next_frame = frame_at(st, now_);
    st.active = false;
    st.head = (st.head + 1) % Depth;
    --st.queued;
    complete(st.active_id, e ? error{} : e.error(), static_cast<std::uint32_t>(n * fb));
  }

  void complete(io::op_id id, error e, std::uint32_t transferred) noexcept {
    if (slot* s = lookup(id))
      s->payload.transferred = transferred;
    const std::int64_t res = e == error{} ? 0 : -static_cast<std::int64_t>(e);
    if (auto h = table_.complete(id, res))
      h.resume();
  }

  // The clocks stop now; every queued and active operation is marked, and poll()
  // completes them with stopped (never from inside stop(), which a task calls). The
  // stream starts afresh with the next operation.
  void stop_stream() noexcept {
    for (stream* st : {&tx_, &rx_}) {
      for (std::size_t i = 0; i < st->queued; ++i) {
        slot* s = lookup(st->queue[(st->head + i) % Depth]);
        if (s == nullptr)
          continue;
        s->payload.stopped = true;
        if (i == 0 && st->active)
          s->payload.stop_frames =
              st->failing ? 0 : (now_ < st->end ? frames_by(*st, now_) : st->frames);
      }
      st->running = false;
    }
  }

  options opts_;
  table_type table_;
  stream tx_{}, rx_{.read = true};
  sink* sink_ = nullptr;
  source* source_ = nullptr;
  bool open_ = false;
  stream_config cfg_{};
  std::uint32_t rate_ = 0, bclk_hz_ = 1, bits_per_frame_ = 1;
  time::instant now_{};
  bool fail_armed_ = false;
  error fail_ = error::fault;
  sim::stats stats_{};
};

} // namespace vtr::i2s::sim
