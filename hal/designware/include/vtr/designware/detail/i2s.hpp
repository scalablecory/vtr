// The bodies of i2s.hpp's i2s_controller (the contract is there).
#pragma once

#include <vtr/designware/i2s.hpp>

namespace vtr::designware {

namespace detail {
inline constexpr std::uint32_t i2s_word_mask(std::uint32_t bits) noexcept {
  return bits >= 32 ? ~0u : (1u << bits) - 1u;
}
inline constexpr std::int64_t i2s_result(i2s::error e) noexcept {
  return e == i2s::error{} ? 0 : -static_cast<std::int64_t>(e);
}
} // namespace detail

// --- the awaiter's policy ---------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
template <bool Read>
auto i2s_controller<B, Clock, Depth>::stream_ops<Read>::finish(i2s_controller&, slot& op) noexcept
    -> result_type {
  i2s::result<void> st{};
  if (0 > op.result)
    st = std::unexpected(static_cast<i2s::error>(-op.result));
  return {st, op.payload.transferred, op.payload.discontinuity, std::move(op.buffer)};
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
template <bool Read>
auto i2s_controller<B, Clock, Depth>::stream_ops<Read>::fail(io::error why,
                                                             vtr::lease&& buffer) noexcept
    -> result_type {
  return {std::unexpected(why == io::error::no_buffer_space ? i2s::error::no_buffer_space
                          : why == io::error::canceled      ? i2s::error::canceled
                          : why == io::error::unsupported   ? i2s::error::unsupported
                          : why == io::error::closed        ? i2s::error::stopped
                                                            : i2s::error::invalid_argument),
          0, false, std::move(buffer)};
}

// --- set-up -----------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
i2s::result<void> i2s_controller<B, Clock, Depth>::start() noexcept {
  using namespace i2s_regs;
  if (open_)
    return std::unexpected(i2s::error::in_use);
  build_ = {};
  if (!cfg_.valid())
    return std::unexpected(i2s::error::invalid_argument);
  const std::uint32_t c1 = rd(comp_param_1), c2 = rd(comp_param_2);
  if (c1 == 0xffff'ffffu || c2 == 0xffff'ffffu) {
    ++stats_.gone;
    return std::unexpected(i2s::error::fault);
  }
  i2s_build b;
  b.fifo_depth = 2u << ((c1 >> comp1_depth_shift) & 3u);
  b.master = (c1 & comp1_master) != 0;
  b.tx = (c1 & comp1_tx) != 0;
  b.rx = (c1 & comp1_rx) != 0;
  b.tx_bits = b.tx ? i2s_word_size_bits(c1 >> comp1_tx_size_shift) : 0;
  b.rx_bits = b.rx ? i2s_word_size_bits(c2 >> comp2_rx_size_shift) : 0;
  const bool apb32 = ((c1 >> comp1_apb_shift) & 3u) == 2;
  if ((!b.tx && !b.rx) || !apb32 || (b.tx && b.tx_bits < 16) || (b.rx && b.rx_bits < 16))
    return std::unexpected(i2s::error::fault);
  wr(ier, 0);
  wr(iter, 0);
  wr(irer, 0);
  wr(cer, 0);
  wr(ch0 + ter, 0);
  wr(ch0 + rer, 0);
  wr(ch0 + imr, int_all);
  imr_ = int_all;
  wr(txffr, 1);
  wr(rxffr, 1);
  tx_on_ = rx_on_ = clock_on_ = false;
  build_ = b;
  return {};
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
i2s::result<typename i2s_controller<B, Clock, Depth>::port>
i2s_controller<B, Clock, Depth>::open(const i2s::stream_config& cfg) noexcept {
  using namespace i2s_regs;
  if (auto r = i2s::check_config(cfg); !r)
    return std::unexpected(r.error());
  if (!started())
    return std::unexpected(i2s::error::fault);
  const std::uint32_t bits = cfg.sample_bits, slot_width = i2s::slot_bits(cfg);
  const auto width_ok = [](std::uint32_t w) { return w == 16 || w == 24 || w == 32; };
  if (cfg.format != i2s::format::i2s || !width_ok(bits) || !width_ok(slot_width) ||
      (build_.tx && bits > build_.tx_bits) || (build_.rx && bits > build_.rx_bits) ||
      (cfg.role == i2s::role::controller) != build_.master)
    return std::unexpected(i2s::error::unsupported);
  std::uint32_t rate = cfg.frame_rate;
  std::uint64_t num = 1'000'000'000ull, den = cfg.frame_rate;
  if (cfg.role == i2s::role::controller) {             // no clock_hz misses every rate by all of it
    const std::uint64_t per_frame = 2ull * slot_width; // bit clocks
    const std::uint64_t wanted = per_frame * cfg.frame_rate;
    const std::uint64_t miss =
        wanted > cfg_.clock_hz ? wanted - cfg_.clock_hz : cfg_.clock_hz - wanted;
    if (miss * 1'000'000ull > std::uint64_t{cfg_.rate_tolerance_ppm} * wanted)
      return std::unexpected(i2s::error::unsupported);
    rate = static_cast<std::uint32_t>((cfg_.clock_hz + per_frame / 2) / per_frame);
    num = per_frame * 1'000'000'000ull;
    den = cfg_.clock_hz;
  }
  if (open_)
    return std::unexpected(i2s::error::in_use);
  open_ = true;
  stream_ = cfg;
  rate_ = rate;
  frame_num_ = num;
  frame_den_ = den;
  wlen_bits_ = bits;
  const std::uint32_t wlen = bits == 16 ? wlen_16 : bits == 24 ? wlen_24 : wlen_32;
  wr(ccr, ((slot_width - 16) / 8) << ccr_wss_shift);
  wr(ch0 + tcr, wlen);
  wr(ch0 + rcr, wlen);
  tx_gap_ = rx_gap_ = false;
  return port(this);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
time::duration i2s_controller<B, Clock, Depth>::frames_time(std::uint64_t frames) const noexcept {
  const std::uint64_t ns = (frames * frame_num_ + frame_den_ - 1) / frame_den_;
  return time::nanoseconds(static_cast<std::int64_t>(ns));
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
io::result<bool> i2s_controller<B, Clock, Depth>::submit(bool read, slot& s,
                                                         const detail::i2s_params& p) noexcept {
  if (!open_)
    return std::unexpected(io::error::closed);
  if (read ? !build_.rx : !build_.tx)
    return std::unexpected(io::error::unsupported);
  const bool ok = read ? i2s::check_read(stream_, p.frames, s.buffer.tailroom()).has_value()
                       : i2s::check_write(stream_, s.buffer.size()).has_value();
  if (!ok)
    return std::unexpected(io::error::invalid_argument);
  s.payload = {};
  s.payload.frames = read ? p.frames : s.buffer.size() / i2s::frame_bytes(stream_);
  s.payload.epoch = epoch_;
  (read ? rx_q_ : tx_q_).push(s);
  return false;
}

// --- the event source ---------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::poll() noexcept {
  bool any = false;
  for (;;) {
    if (finish_stopped() || tx_q_.complete_canceled(detail::i2s_result(i2s::error::canceled)) ||
        rx_q_.complete_canceled(detail::i2s_result(i2s::error::canceled))) {
      any = true;
      continue;
    }
    stop_pending_ = false;
    const time::instant now = clock_->now();
    std::uint32_t isr = 0;
    if (tx_on_ || rx_on_) {
      isr = rd(i2s_regs::ch0 + i2s_regs::isr);
      if (isr == 0xffff'ffffu) { // a dropped link: both directions fail
        ++stats_.gone;
        if (tx_on_)
          (void)fail_tx(i2s::error::fault);
        if (rx_on_)
          (void)fail_rx(i2s::error::fault);
        any = true;
        continue;
      }
    }
    if (step_tx(now, isr) || step_rx(now, isr)) {
      any = true;
      continue;
    }
    break;
  }
  update_mask();
  return any;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
time::instant i2s_controller<B, Clock, Depth>::next_due() const noexcept {
  const time::instant now = clock_->now();
  if (stop_pending_ || tx_q_.any_canceled() || rx_q_.any_canceled())
    return now;
  if (!tx_q_.empty() && (!tx_on_ || ring_count_ == 0))
    return now; // a write waits to start the stream or to follow a dry one
  if ((active_ == nullptr && !rx_q_.empty()) || (active_ != nullptr && active_->payload.cancel))
    return now;
  time::instant due = time::instant::max();
  if (ring_count_ != 0) {
    const tx_entry& back = ring_[(ring_head_ + ring_count_ - 1) % Depth];
    const slot* s = const_cast<queue_type&>(tx_q_).table().lookup(back.id);
    if (back.pushed < back.frames && s != nullptr && s->payload.cancel)
      return now;
    due = tx_deadline_;
    if (!cfg_.interrupts && tx_poll_ < due)
      due = tx_poll_;
  }
  if (active_ != nullptr) {
    if (rx_deadline_ < due)
      due = rx_deadline_;
    if (!cfg_.interrupts && rx_poll_ < due)
      due = rx_poll_;
  }
  return due;
}

// What stop() ended: the writes it found in the FIFO, the read filling, then the queued
// operations of its epoch, one a call.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::finish_stopped() noexcept {
  const std::int64_t stopped = detail::i2s_result(i2s::error::stopped);
  if (ring_count_ != 0) {
    const tx_entry entry = ring_[ring_head_];
    slot* s = tx_slot(entry);
    if (s != nullptr && s->payload.epoch != epoch_) {
      ring_head_ = (ring_head_ + 1) % Depth;
      --ring_count_;
      s->payload.transferred = s->payload.done * i2s::frame_bytes(stream_);
      tx_q_.complete(entry.id, stopped);
      return true;
    }
  }
  if (active_ != nullptr && active_->payload.epoch != epoch_)
    return complete_rx(i2s::error::stopped);
  for (queue_type* q : {&tx_q_, &rx_q_}) {
    io::op_id id{};
    slot* s = q->front(id);
    if (s != nullptr && s->payload.epoch != epoch_) {
      q->pop();
      s->payload.transferred = 0;
      q->complete(id, stopped);
      return true;
    }
  }
  return false;
}

// --- writes -----------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
std::uint32_t i2s_controller<B, Clock, Depth>::entry_left(const tx_entry& e) const noexcept {
  if (left_ <= e.start)
    return 0;
  const std::uint64_t gone = left_ - e.start;
  return gone < e.pushed ? static_cast<std::uint32_t>(gone) : e.pushed;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::start_tx(time::instant now) noexcept {
  using namespace i2s_regs;
  wr(txffr, 1);
  pushed_ = left_ = 0;
  tfcr_ = chunk() - 1;
  wr(ch0 + tfcr, tfcr_);
  wr(ch0 + ter, 1);
  wr(ier, 1);
  tx_fresh_ = true;
  push(build_.fifo_depth, now);
  wr(iter, 1);
  tx_on_ = true;
  if (!clock_on_) {
    if (build_.master)
      wr(cer, 1);
    clock_on_ = true;
  }
  set_tfcr();
}

// Takes the next queued write into the ring (it is about to have frames in the FIFO), with
// its discontinuity: false at the stream's start, true after a failure or when the FIFO was
// seen empty a frame or more ago.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::begin_write(time::instant now) noexcept {
  io::op_id id{};
  slot* s = tx_q_.front(id);
  if (s == nullptr || s->payload.cancel || s->payload.epoch != epoch_ || ring_count_ == Depth)
    return false;
  tx_q_.pop();
  if (ring_count_ == 0) {
    if (tx_gap_) {
      s->payload.discontinuity = true;
    } else if (!tx_fresh_ && now >= dry_at_ + frames_time(1)) {
      s->payload.discontinuity = true;
      ++stats_.underruns;
    }
    tx_deadline_ = now + frames_time(build_.fifo_depth + 1u) + cfg_.slack;
  }
  tx_gap_ = tx_fresh_ = false;
  ring_[(ring_head_ + ring_count_) % Depth] = {id, pushed_, s->payload.frames, 0, false};
  ++ring_count_;
  return true;
}

// Writes up to `room` frames into the FIFO, from the ring's last write and then the queue.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::push(std::uint32_t room, time::instant now) noexcept {
  using namespace i2s_regs;
  const std::uint32_t mask = detail::i2s_word_mask(wlen_bits_);
  const auto bits = static_cast<std::uint8_t>(wlen_bits_);
  while (room > 0) {
    tx_entry* back = ring_count_ == 0 ? nullptr : &ring_[(ring_head_ + ring_count_ - 1) % Depth];
    if (back == nullptr || back->pushed == back->frames) {
      if (!begin_write(now))
        return;
      continue;
    }
    const slot* s = tx_slot(*back);
    if (s == nullptr)
      return;
    const std::span<const std::byte> in = s->buffer.bytes();
    const std::uint32_t remaining = back->frames - back->pushed;
    const std::uint32_t n = remaining < room ? remaining : room;
    for (std::uint32_t i = 0; i < n; ++i) {
      const std::uint32_t frame = back->pushed + i;
      wr(ch0 + lthr, static_cast<std::uint32_t>(i2s::load_sample(in, 2 * frame, bits)) & mask);
      wr(ch0 + rthr, static_cast<std::uint32_t>(i2s::load_sample(in, 2 * frame + 1, bits)) & mask);
    }
    back->pushed += n;
    pushed_ += n;
    room -= n;
  }
}

// TFCR: half the FIFO, or lower so that TXFE says the oldest write's last frame has left.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::set_tfcr() noexcept {
  std::uint32_t level = chunk() - 1;
  if (ring_count_ != 0) {
    const tx_entry& front = ring_[ring_head_];
    if (front.pushed == front.frames) {
      const std::uint64_t after = pushed_ - (front.start + front.frames);
      if (after < level)
        level = static_cast<std::uint32_t>(after);
    }
  }
  if (level != tfcr_) {
    wr(i2s_regs::ch0 + i2s_regs::tfcr, level);
    tfcr_ = level;
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::step_tx(time::instant now, std::uint32_t isr) noexcept {
  using namespace i2s_regs;
  if (!tx_on_) {
    if (ring_count_ != 0 || tx_q_.empty())
      return false;
    start_tx(now);
    tx_poll_ = now;
    return false;
  }
  if ((isr & int_txfo) != 0) {
    (void)rd(ch0 + tor);
    ++stats_.faults;
    return fail_tx(i2s::error::fault);
  }
  const bool room_known = (isr & int_txfe) != 0 || ring_count_ == 0;
  if ((isr & int_txfe) != 0 && ring_count_ != 0) {
    const std::uint64_t known = pushed_ > tfcr_ ? pushed_ - tfcr_ : 0;
    if (known > left_) {
      left_ = known;
      tx_deadline_ = now + frames_time(build_.fifo_depth + 1u) + cfg_.slack;
    }
    const tx_entry& front = ring_[ring_head_];
    if (front.pushed == front.frames && front.start + front.frames <= left_)
      return complete_tx_front(front.cut ? i2s::error::canceled : i2s::error{});
  }
  if (ring_count_ != 0) { // a cancel stops a write that is partly in the FIFO there
    tx_entry& back = ring_[(ring_head_ + ring_count_ - 1) % Depth];
    const slot* s = tx_slot(back);
    if (back.pushed < back.frames && s != nullptr && s->payload.cancel) {
      back.frames = back.pushed;
      back.cut = true;
    }
  }
  if (room_known)
    push(build_.fifo_depth - static_cast<std::uint32_t>(pushed_ - left_), now);
  if (ring_count_ != 0 && now >= tx_deadline_) {
    ++stats_.timeouts;
    return fail_tx(i2s::error::timeout);
  }
  set_tfcr();
  // Polled: every frame while the last write drains (its end is when the stream runs dry),
  // else every half chunk.
  const tx_entry& back = ring_[(ring_head_ + ring_count_ + Depth - 1) % Depth];
  const bool draining = ring_count_ != 0 && back.pushed == back.frames && tx_q_.empty();
  const std::uint32_t every = draining || chunk() < 2 ? 1 : chunk() / 2;
  tx_poll_ = now + frames_time(every);
  return false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::complete_tx_front(i2s::error e) noexcept {
  const tx_entry entry = ring_[ring_head_];
  ring_head_ = (ring_head_ + 1) % Depth;
  --ring_count_;
  const time::instant now = clock_->now();
  if (ring_count_ == 0)
    dry_at_ = now; // its last frame was the last pushed, and it has left
  tx_deadline_ = now + frames_time(build_.fifo_depth + 1u) + cfg_.slack;
  if (slot* s = tx_slot(entry))
    s->payload.transferred = entry.pushed * i2s::frame_bytes(stream_);
  tx_q_.complete(entry.id, detail::i2s_result(e));
  return true;
}

// Ends the transmit stream with `e`: disabled and flushed, and every write in the FIFO
// completed with the frames known to have left. The next write starts afresh.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::fail_tx(i2s::error e) noexcept {
  std::array<tx_entry, Depth> ended{};
  std::array<std::uint32_t, Depth> played{};
  const std::size_t count = ring_count_;
  for (std::size_t i = 0; i < count; ++i) {
    ended[i] = ring_[(ring_head_ + i) % Depth];
    played[i] = entry_left(ended[i]);
  }
  ring_count_ = 0;
  stop_tx_hw();
  stop_clock_if_idle();
  tx_gap_ = true;
  update_mask();
  for (std::size_t i = 0; i < count; ++i) {
    if (slot* s = tx_slot(ended[i]))
      s->payload.transferred = played[i] * i2s::frame_bytes(stream_);
    tx_q_.complete(ended[i].id, detail::i2s_result(e));
  }
  return true;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::stop_tx_hw() noexcept {
  using namespace i2s_regs;
  wr(iter, 0);
  wr(ch0 + ter, 0);
  wr(txffr, 1);
  tx_on_ = false;
  pushed_ = left_ = 0;
}

// --- reads ------------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::start_rx() noexcept {
  using namespace i2s_regs;
  wr(rxffr, 1);
  (void)rd(ch0 + ror);
  set_rfcr();
  wr(ch0 + rer, 1);
  wr(ier, 1);
  wr(irer, 1);
  rx_on_ = true;
  if (!clock_on_) {
    if (build_.master)
      wr(cer, 1);
    clock_on_ = true;
  }
}

// Takes the next queued read as the filling one, with its discontinuity: false at the
// stream's start, true after a failure or when it starts a frame or more after the last read
// ended (the frames between are flushed).
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::begin_read(time::instant now) noexcept {
  using namespace i2s_regs;
  io::op_id id{};
  slot* s = rx_q_.front(id);
  if (s == nullptr || s->payload.cancel || s->payload.epoch != epoch_)
    return false;
  rx_q_.pop();
  active_ = s;
  active_id_ = id;
  if (!rx_on_) {
    s->payload.discontinuity = rx_gap_;
    start_rx();
  } else if (now >= idle_at_ + frames_time(1)) {
    wr(rxffr, 1);
    (void)rd(ch0 + ror);
    s->payload.discontinuity = true;
    ++stats_.overruns;
  }
  rx_gap_ = false;
  set_rfcr();
  rx_deadline_ = now + frames_time(rfcr_ + 2u) + cfg_.slack;
  rx_poll_ = now;
  return true;
}

// RFCR: half the FIFO, or the filling read's remaining frames, less one.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::set_rfcr() noexcept {
  std::uint32_t frames = chunk();
  if (active_ != nullptr) {
    const std::uint32_t remaining = active_->payload.frames - active_->payload.done;
    if (remaining < frames)
      frames = remaining;
  }
  const std::uint32_t level = frames == 0 ? 0 : frames - 1;
  if (level != rfcr_ || !rx_on_) {
    wr(i2s_regs::ch0 + i2s_regs::rfcr, level);
    rfcr_ = level;
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::read_frames(std::uint32_t n) noexcept {
  using namespace i2s_regs;
  detail::i2s_payload& p = active_->payload;
  const std::span<std::byte> out = active_->buffer.spare();
  const auto bits = static_cast<std::uint8_t>(wlen_bits_);
  for (std::uint32_t i = 0; i < n; ++i) {
    const std::uint32_t left = rd(ch0 + lrbr), right = rd(ch0 + rrbr);
    const std::uint32_t frame = p.done + i;
    // store_sample sign-extends from the sample's bits, which are WLEN's.
    i2s::store_sample(out, 2 * frame, bits, static_cast<std::int32_t>(left));
    i2s::store_sample(out, 2 * frame + 1, bits, static_cast<std::int32_t>(right));
  }
  p.done += n;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::step_rx(time::instant now, std::uint32_t isr) noexcept {
  using namespace i2s_regs;
  if (active_ == nullptr) {
    if (!begin_read(now))
      return false;
    isr = rd(ch0 + i2s_regs::isr);
    if (isr == 0xffff'ffffu) {
      ++stats_.gone;
      return fail_rx(i2s::error::fault);
    }
  }
  if ((isr & int_rxfo) != 0) { // serviced too late: frames were lost within this read
    (void)rd(ch0 + ror);
    wr(rxffr, 1);
    ++stats_.overruns;
    active_->payload.discontinuity = true;
    isr &= ~int_rxda; // the flush emptied the FIFO
  }
  if ((isr & int_rxda) != 0) {
    const std::uint32_t remaining = active_->payload.frames - active_->payload.done;
    const std::uint32_t ready = rfcr_ + 1;
    read_frames(ready < remaining ? ready : remaining);
    rx_deadline_ = now + frames_time(chunk() + 2u) + cfg_.slack;
    if (active_->payload.done == active_->payload.frames)
      return complete_rx(i2s::error{});
  }
  if (active_->payload.cancel)
    return complete_rx(i2s::error::canceled);
  if (now >= rx_deadline_) {
    ++stats_.timeouts;
    return fail_rx(i2s::error::timeout);
  }
  set_rfcr();
  const std::uint32_t every = (rfcr_ + 1) / 2;
  rx_poll_ = now + frames_time(every == 0 ? 1 : every);
  return false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::complete_rx(i2s::error e) noexcept {
  slot* s = std::exchange(active_, nullptr);
  const std::uint32_t bytes = s->payload.done * i2s::frame_bytes(stream_);
  s->buffer.commit(bytes);
  s->payload.transferred = bytes;
  idle_at_ = clock_->now();
  update_mask();
  rx_q_.complete(active_id_, detail::i2s_result(e));
  return true;
}

// Ends the receive stream with `e`: disabled and flushed, the filling read completed with
// what it has. The next read starts afresh.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool i2s_controller<B, Clock, Depth>::fail_rx(i2s::error e) noexcept {
  stop_rx_hw();
  stop_clock_if_idle();
  rx_gap_ = true;
  if (active_ == nullptr)
    return true;
  return complete_rx(e);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::stop_rx_hw() noexcept {
  using namespace i2s_regs;
  wr(irer, 0);
  wr(ch0 + rer, 0);
  wr(rxffr, 1);
  rx_on_ = false;
}

// --- both -------------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::stop_clock_if_idle() noexcept {
  if (tx_on_ || rx_on_ || !clock_on_)
    return;
  if (build_.master)
    wr(i2s_regs::cer, 0);
  wr(i2s_regs::ier, 0);
  clock_on_ = false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::update_mask() noexcept {
  using namespace i2s_regs;
  if (!started())
    return;
  std::uint32_t mask = int_all;
  if (cfg_.interrupts) {
    if (tx_on_)
      mask &= ~int_txfo;
    if (tx_on_ && ring_count_ != 0)
      mask &= ~int_txfe;
    if (rx_on_ && active_ != nullptr)
      mask &= ~(int_rxda | int_rxfo);
  }
  if (mask != imr_) {
    wr(ch0 + imr, mask);
    imr_ = mask;
  }
}

// The clocks and both directions stop now; what was pending belongs to the old epoch and
// poll() completes it with stopped (never from here, which a task calls).
template <regs::bus B, time::clock Clock, std::size_t Depth>
void i2s_controller<B, Clock, Depth>::stop_stream() noexcept {
  for (std::size_t i = 0; i < ring_count_; ++i) {
    const tx_entry& entry = ring_[(ring_head_ + i) % Depth];
    if (slot* s = tx_slot(entry))
      s->payload.done = entry_left(entry);
  }
  if (tx_on_)
    stop_tx_hw();
  if (rx_on_)
    stop_rx_hw();
  stop_clock_if_idle();
  tx_gap_ = rx_gap_ = false;
  ++epoch_;
  stop_pending_ = true;
  update_mask();
}

} // namespace vtr::designware
