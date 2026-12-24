// The bodies of pcm.hpp's functions. Their declarations and contracts are in `../pcm.hpp`,
// which includes this file at its end; included first, it includes pcm.hpp, which then
// finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/pcm.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

namespace detail {
constexpr std::int64_t pcm_result(i2s::error why) noexcept {
  return why == i2s::error{} ? 0 : -static_cast<std::int64_t>(why);
}
} // namespace detail

// --- the awaiter's policy ---------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
template <bool Read>
auto pcm_controller<B, Clock, Depth>::stream_ops<Read>::finish(pcm_controller&, slot& op) noexcept
    -> result_type {
  i2s::result<void> status{};
  if (0 > op.result)
    status = std::unexpected(static_cast<i2s::error>(-op.result));
  return {status, op.payload.transferred, op.payload.discontinuity, std::move(op.buffer)};
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
template <bool Read>
auto pcm_controller<B, Clock, Depth>::stream_ops<Read>::fail(io::error why,
                                                             vtr::lease&& buffer) noexcept
    -> result_type {
  return {std::unexpected(why == io::error::no_buffer_space ? i2s::error::no_buffer_space
                          : why == io::error::canceled      ? i2s::error::canceled
                          : why == io::error::closed        ? i2s::error::stopped
                                                            : i2s::error::invalid_argument),
          0, false, std::move(buffer)};
}

// --- opening ----------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
pcm_controller<B, Clock, Depth>::pcm_controller(B bus, cprman<B>& clocks, Clock& clock,
                                                const pcm_config& config)
    : bus_(bus), clocks_(&clocks), clock_(&clock), config_(config) {
  if (!config.valid())
    raise<invalid_argument>(error::bad_config);
  if (const clock_state now = clocks.state(clocks::pcm); now.enabled || now.busy)
    raise<state_conflict>(error::in_use);
  wr(pcm_regs::cs, 0);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
i2s::result<typename pcm_controller<B, Clock, Depth>::port>
pcm_controller<B, Clock, Depth>::open(const i2s::stream_config& cfg) noexcept {
  if (const auto checked = i2s::check_config(cfg); !checked)
    return std::unexpected(checked.error());
  if (cfg.channels > 2)
    return std::unexpected(i2s::error::unsupported);
  const pcm_format layout = pcm_layout(cfg);
  const std::uint64_t wanted = std::uint64_t{cfg.frame_rate} * layout.frame_bits;
  std::uint64_t bit_hz = wanted;
  if (cfg.role == i2s::role::controller) {
    const std::uint64_t from = clocks_->source_rate(config_.source, clocks::pcm.parents);
    if (wanted > 0xffff'ffffu)
      return std::unexpected(i2s::error::unsupported);
    const auto divisor =
        cprman<B>::divisor_for(clocks::pcm, from, static_cast<std::uint32_t>(wanted), config_.mash);
    if (!divisor || gpclk_peak_hz(from, *divisor, config_.mash) / 1000 >
                        (config_.mash == 0 ? gpclk_max_hz : gpclk_mash_max_hz) / 1000)
      return std::unexpected(i2s::error::unsupported);
    bit_hz = from * 4096 / *divisor;
    const std::uint64_t miss = bit_hz > wanted ? bit_hz - wanted : wanted - bit_hz;
    if (miss * 1'000'000u > std::uint64_t{config_.rate_tolerance_ppm} * wanted)
      return std::unexpected(i2s::error::unsupported);
  }
  if (std::exchange(open_, true))
    return std::unexpected(i2s::error::in_use);
  stream_ = cfg;
  layout_ = layout;
  bit_hz_ = bit_hz;
  rate_ = static_cast<std::uint32_t>((bit_hz + layout.frame_bits / 2) / layout.frame_bits);
  tx_gap_ = rx_gap_ = false;
  return port(this);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
io::result<bool>
pcm_controller<B, Clock, Depth>::submit(bool read, slot& op,
                                        const detail::pcm_params& params) noexcept {
  if (!open_)
    return std::unexpected(io::error::closed);
  const bool valid = read
                         ? i2s::check_read(stream_, params.frames, op.buffer.tailroom()).has_value()
                         : i2s::check_write(stream_, op.buffer.size()).has_value();
  if (!valid)
    return std::unexpected(io::error::invalid_argument);
  op.payload = {};
  op.payload.words =
      (read ? params.frames : op.buffer.size() / i2s::frame_bytes(stream_)) * layout_.frame_words;
  op.payload.epoch = epoch_;
  (read ? rx_q_ : tx_q_).push(op);
  return false;
}

// --- the event source -------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::poll() noexcept {
  bool any = false;
  for (;;) {
    if (finish_stopped() || tx_q_.complete_canceled(detail::pcm_result(i2s::error::canceled)) ||
        rx_q_.complete_canceled(detail::pcm_result(i2s::error::canceled))) {
      any = true;
      continue;
    }
    stop_pending_ = false;
    const time::instant now = clock_->now();
    bool completed = false;
    if (stage_ == stage::off) {
      if (tx_q_.empty() && rx_q_.empty())
        return any;
      completed = begin(now);
    } else if (stage_ != stage::running) {
      completed = settle(now);
    } else {
      completed = step_tx(now) || step_rx(now);
    }
    if (!completed)
      return any;
    any = true;
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
time::instant pcm_controller<B, Clock, Depth>::next_due() const noexcept {
  const time::instant now = clock_->now();
  if (stop_pending_ || tx_q_.any_canceled() || rx_q_.any_canceled())
    return now;
  if (stage_ == stage::off)
    return tx_q_.empty() && rx_q_.empty() ? time::instant::max() : now;
  if (stage_ != stage::running)
    return settle_poll_ < settle_deadline_ ? settle_poll_ : settle_deadline_;
  if ((ring_count_ == 0 && !tx_q_.empty()) || (active_ == nullptr && !rx_q_.empty()) ||
      (active_ != nullptr && active_->payload.cancel))
    return now;
  time::instant due = time::instant::max();
  if (ring_count_ != 0)
    due = tx_poll_ < tx_deadline_ ? tx_poll_ : tx_deadline_;
  if (active_ != nullptr) {
    const time::instant rx = rx_poll_ < rx_deadline_ ? rx_poll_ : rx_deadline_;
    due = rx < due ? rx : due;
  }
  return due;
}

// What stop() ended, one operation a call: the writes it found in the FIFO, the read
// filling, then the queued operations of its epoch.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::finish_stopped() noexcept {
  const std::int64_t stopped = detail::pcm_result(i2s::error::stopped);
  if (ring_count_ != 0) {
    const tx_entry entry = ring_[ring_head_];
    if (const slot* op = tx_slot(entry); op != nullptr && op->payload.epoch != epoch_) {
      ring_head_ = (ring_head_ + 1) % Depth;
      --ring_count_;
      tx_q_.complete(entry.id, stopped); // `transferred` was set by stop_stream()
      return true;
    }
  }
  if (active_ != nullptr && active_->payload.epoch != epoch_) {
    slot* op = std::exchange(active_, nullptr);
    op->buffer.commit(op->payload.transferred); // set by stop_stream() too
    rx_q_.complete(active_id_, stopped);
    return true;
  }
  for (queue_type* queue : {&tx_q_, &rx_q_}) {
    io::op_id id{};
    const slot* op = queue->front(id);
    if (op != nullptr && op->payload.epoch != epoch_) {
      queue->pop();
      queue->complete(id, stopped);
      return true;
    }
  }
  return false;
}

// --- setting up and stopping ------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::begin(time::instant now) noexcept {
  using namespace pcm_regs;
  if (stream_.role == i2s::role::controller) {
    const auto wanted = static_cast<std::uint32_t>(stream_.frame_rate * layout_.frame_bits);
    if (!clocks_->set_rate(clocks::pcm, config_.source, wanted, config_.mash)) {
      ++stats_.faults;
      return fail_all(i2s::error::fault);
    }
  }
  wr(cs, cs_en | cs_stby);
  wr(mode, layout_.mode);
  wr(rxc, layout_.channels);
  wr(txc, layout_.channels);
  wr(inten, 0);
  // SYNC reads as an earlier stream left it: wait for the other value.
  cs_ = cs_en | cs_stby | (rd(cs) & cs_sync);
  stage_ = stage::waking;
  settle_deadline_ = now + bits_time(8) + config_.slack;
  flip_sync(0, now);
  return false;
}

// Writes CS_A with SYNC inverted and `with` set once: its echo is two bit clocks away.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::flip_sync(std::uint32_t with, time::instant now) noexcept {
  cs_ ^= pcm_regs::cs_sync;
  wr(pcm_regs::cs, cs_ | with);
  settle_poll_ = now + bits_time(3);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::settle(time::instant now) noexcept {
  using namespace pcm_regs;
  if (((rd(cs) ^ cs_) & cs_sync) != 0) {
    if (now >= settle_deadline_) {
      ++stats_.timeouts;
      return fail_all(i2s::error::timeout);
    }
    settle_poll_ = now + bits_time(1);
    return false;
  }
  if (stage_ == stage::waking) {
    stage_ = stage::awake; // two clocks of STBY's four
    flip_sync(0, now);
  } else if (stage_ == stage::awake) {
    stage_ = stage::clearing;
    flip_sync(cs_txclr | cs_rxclr | cs_txerr | cs_rxerr, now);
  } else {
    stage_ = stage::running;
    pushed_ = played_ = 0;
    tx_dry_ = tx_unaligned_ = rx_skip_ = false;
    return step_tx(now) || step_rx(now);
  }
  return false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::halt() noexcept {
  if (stage_ == stage::off)
    return;
  wr(pcm_regs::cs, 0);
  if (stream_.role == i2s::role::controller)
    (void)clocks_->stop(clocks::pcm); // one that does not stop fails the next begin()
  stage_ = stage::off;
  cs_ = 0;
}

// The block stops now; what was pending belongs to the old epoch and poll() completes it
// with stopped (never from here, which a task calls). What each operation moved is counted
// here: before that poll() another stream may be open, whose frames have another size.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::stop_stream() noexcept {
  for (std::size_t i = 0; i < ring_count_; ++i) {
    const tx_entry& entry = ring_[(ring_head_ + i) % Depth];
    if (slot* op = tx_slot(entry); op != nullptr && op->payload.epoch == epoch_)
      op->payload.transferred = played_bytes(entry);
  }
  if (active_ != nullptr && active_->payload.epoch == epoch_)
    active_->payload.transferred = filled_bytes(active_->payload);
  halt();
  tx_gap_ = rx_gap_ = false;
  ++epoch_;
  stop_pending_ = true;
}

// Stops the block and completes with `why` the operations under way, or where a direction
// has none the first that waits. The next to start has a discontinuity.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::fail_all(i2s::error why) noexcept {
  std::array<tx_entry, Depth> ended{};
  std::size_t count = ring_count_;
  for (std::size_t i = 0; i < count; ++i) {
    ended[i] = ring_[(ring_head_ + i) % Depth];
    if (slot* op = tx_slot(ended[i]))
      op->payload.transferred = played_bytes(ended[i]);
  }
  ring_count_ = 0;
  if (count == 0 && tx_q_.front(ended[0].id) != nullptr) {
    tx_q_.pop();
    count = 1;
  }
  io::op_id read{};
  const bool filling = active_ != nullptr;
  const bool read_waits = !filling && rx_q_.front(read) != nullptr;
  if (read_waits)
    rx_q_.pop();
  halt();
  tx_gap_ = rx_gap_ = true;
  // Each completion may resume a task that submits again: nothing below reads the queues.
  for (std::size_t i = 0; i < count; ++i)
    tx_q_.complete(ended[i].id, detail::pcm_result(why));
  if (filling)
    (void)complete_rx(why);
  else if (read_waits)
    rx_q_.complete(read, detail::pcm_result(why));
  return true;
}

// --- writes -----------------------------------------------------------------------------------

// Whether a write has words that are not in the FIFO yet.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::tx_more() noexcept {
  if (!tx_q_.empty())
    return true;
  if (ring_count_ == 0 || tx_back().cut)
    return false;
  const slot* op = tx_slot(tx_back());
  return op != nullptr && op->payload.done < op->payload.words;
}

// The whole frames of a write that are known to have been played, in bytes.
template <regs::bus B, time::clock Clock, std::size_t Depth>
std::uint32_t pcm_controller<B, Clock, Depth>::played_bytes(const tx_entry& entry) noexcept {
  const slot* op = tx_slot(entry);
  if (op == nullptr)
    return 0;
  const std::uint64_t waiting = entry.end > played_ ? entry.end - played_ : 0;
  const std::uint64_t words = op->payload.done > waiting ? op->payload.done - waiting : 0;
  return static_cast<std::uint32_t>(words / layout_.frame_words) * i2s::frame_bytes(stream_);
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::step_tx(time::instant now) noexcept {
  if (!tx_on()) {
    if (tx_q_.empty())
      return false;
    push(now);
    if (ring_count_ == 0)
      return false;
    cs_ |= pcm_regs::cs_txon;
    wr(pcm_regs::cs, cs_);
    tx_deadline_ = now + bound();
    schedule_tx(now);
    return false;
  }
  if (ring_count_ == 0 && tx_q_.empty())
    return false;
  observe_tx(now);
  if (complete_front())
    return true;
  if (tx_more())
    push(now);
  if (ring_count_ != 0 && now >= tx_deadline_) {
    ++stats_.timeouts;
    return fail_all(i2s::error::timeout);
  }
  schedule_tx(now);
  return false;
}

// The next look at the FIFO: a service interval on, or where nothing is left to push, when
// its last frame may be playing, and four times a frame from then until it has been played.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::schedule_tx(time::instant now) noexcept {
  tx_poll_ = now + words_time(pcm_service_words);
  if (tx_more())
    return;
  const time::instant last = tx_end_ - frames_time(1);
  const time::instant look = last > now ? last : now + bits_time(layout_.frame_bits / 4);
  tx_poll_ = look < tx_poll_ ? look : tx_poll_;
}

// Reads what the FIFO tells: that it ran dry, that it is empty (its last frame is playing),
// or that it is not full.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::observe_tx(time::instant now) noexcept {
  using namespace pcm_regs;
  const std::uint32_t status = rd(cs);
  const bool empty = (status & cs_txe) != 0;
  if ((status & cs_txerr) != 0) {
    wr(cs, cs_ | cs_txerr);
    tx_dry_ = true;
  }
  // What left the FIFO before the frame that is playing now has been played.
  std::uint64_t behind = empty ? layout_.frame_words : fifo_words_ + layout_.frame_words;
  if (empty && tx_dry_)
    behind = 0;
  if (pushed_ >= behind && pushed_ - behind > played_) {
    played_ = pushed_ - behind;
    tx_deadline_ = now + bound();
  }
}

// Takes the next queued write into the ring: its first word goes into the FIFO next.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::begin_write() noexcept {
  io::op_id id{};
  slot* op = tx_q_.front(id);
  if (op == nullptr || op->payload.cancel || op->payload.epoch != epoch_)
    return false;
  tx_q_.pop();
  op->payload.discontinuity = std::exchange(tx_gap_, false);
  ring_[(ring_head_ + ring_count_) % Depth] = {id, pushed_, false};
  ++ring_count_;
  return true;
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::note_gap(slot& op) noexcept {
  op.payload.discontinuity = true;
  ++stats_.underruns;
}

// The write's next word: a sample, or a frame's two of 16 bits, the first in the low half.
template <regs::bus B, time::clock Clock, std::size_t Depth>
std::uint32_t pcm_controller<B, Clock, Depth>::word_of(const slot& op) const noexcept {
  const auto in = op.buffer.bytes();
  const std::uint32_t at = op.payload.done;
  if (layout_.packed)
    return (static_cast<std::uint32_t>(i2s::load_sample(in, 2 * at, 16)) & 0xffffu) |
           static_cast<std::uint32_t>(i2s::load_sample(in, 2 * at + 1, 16)) << 16;
  const std::uint8_t bits = stream_.sample_bits;
  return static_cast<std::uint32_t>(i2s::load_sample(in, at, bits)) &
         (bits == 32 ? ~0u : (1u << bits) - 1u);
}

// Fills the FIFO from the ring's last write and then the queue.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::push(time::instant now) noexcept {
  using namespace pcm_regs;
  const bool split = layout_.frame_words == 2;
  const std::uint64_t before = pushed_;
  bool gap = tx_dry_;
  if (tx_on() && ring_count_ == 0)
    tx_deadline_ = now + bound();
  slot* op = ring_count_ != 0 ? tx_slot(tx_back()) : nullptr;
  if (gap && split) {
    wr(fifo, 0); // a frame of silence, while the loop below finds which channel is next
    wr(fifo, 0);
    pushed_ += 2;
    tx_unaligned_ = true;
  }
  bool full = false;
  bool pending = gap; // the gap is reported by the write that follows it
  while (!full) {
    if (ring_count_ == 0 || tx_back().cut || op == nullptr ||
        op->payload.done == op->payload.words) {
      if (!begin_write())
        break;
      op = tx_slot(tx_back());
    }
    detail::pcm_payload& p = op->payload;
    while (p.done < p.words) {
      if (p.cancel && p.done % layout_.frame_words == 0) {
        tx_back().cut = true; // it ends after a whole frame
        break;
      }
      std::uint32_t status = rd(cs);
      if (tx_on() && (status & cs_txerr) != 0) {
        ran_dry(*op, gap);
        status = rd(cs);
      }
      if ((status & cs_txd) == 0) {
        full = true;
        break;
      }
      if (std::exchange(tx_unaligned_, false) && !align_tx(p, status))
        continue;
      if (std::exchange(pending, false))
        note_gap(*op);
      wr(fifo, word_of(*op));
      ++p.done;
      ++pushed_;
    }
    tx_back().end = pushed_;
  }
  tx_dry_ = false;
  if (!tx_on() && full)
    fifo_words_ = static_cast<std::uint32_t>(pushed_);
  // When the FIFO will have played it all: known afresh whenever it is full.
  if (full || tx_end_ < now || !tx_on())
    tx_end_ = now;
  tx_end_ = tx_end_ + words_time(full ? fifo_words_ : static_cast<std::uint32_t>(pushed_ - before));
  // Dry, yet not empty: before its last words, not after them (observe_tx() sees that).
  if (tx_on() && op != nullptr && (rd(cs) & (cs_txerr | cs_txe)) == cs_txerr)
    ran_dry(*op, gap);
}

// The FIFO ran dry while push() filled it with `op`: reports that once (`gap`), clears the
// error and has the channels compared before the next word.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::ran_dry(slot& op, bool& gap) noexcept {
  if (!std::exchange(gap, true))
    note_gap(op);
  wr(pcm_regs::cs, cs_ | pcm_regs::cs_txerr);
  tx_unaligned_ = layout_.frame_words == 2;
}

// In a stream of two words a frame whose FIFO ran dry: whether the channel that `status` says
// the FIFO wants next is the one `p` has next. If not, one word is played as silence, or
// skipped, and the next status read finds them equal.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::align_tx(detail::pcm_payload& p,
                                               std::uint32_t status) noexcept {
  const bool second_next = p.done % 2 != 0;
  const bool second_due = (status & pcm_regs::cs_txsync) == 0;
  if (second_due == second_next)
    return true;
  if (second_due) {
    wr(pcm_regs::fifo, 0);
    ++pushed_;
  } else {
    ++p.done; // its first channel was played as a second one
  }
  return false;
}

// Completes the oldest write if its last frame has been played.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::complete_front() noexcept {
  if (ring_count_ == 0)
    return false;
  const tx_entry entry = ring_[ring_head_];
  slot* op = tx_slot(entry);
  const bool whole = op != nullptr && op->payload.done == op->payload.words;
  if ((!whole && !entry.cut) || entry.end > played_)
    return false;
  ring_head_ = (ring_head_ + 1) % Depth;
  --ring_count_;
  if (op != nullptr)
    op->payload.transferred = played_bytes(entry);
  tx_q_.complete(entry.id, detail::pcm_result(entry.cut ? i2s::error::canceled : i2s::error{}));
  return true;
}

// --- reads ------------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::step_rx(time::instant now) noexcept {
  using namespace pcm_regs;
  if (active_ == nullptr && !begin_read(now))
    return false;
  if ((rd(cs) & cs_rxerr) != 0) { // serviced too late: samples were lost within this read
    drain_rx();
    active_->payload.done -= active_->payload.done % layout_.frame_words;
    active_->payload.discontinuity = true;
    ++stats_.overruns;
  }
  const std::uint32_t before = active_->payload.done;
  take_words();
  const detail::pcm_payload& p = active_->payload;
  if (p.done != before)
    rx_deadline_ = now + bound();
  if (p.done == p.words)
    return complete_rx(i2s::error{});
  if (p.cancel)
    return complete_rx(i2s::error::canceled);
  if (now >= rx_deadline_) {
    ++stats_.timeouts;
    return fail_all(i2s::error::timeout);
  }
  const std::uint32_t left = p.words - p.done;
  rx_poll_ = now + words_time(left < pcm_service_words ? left : pcm_service_words);
  return false;
}

// Takes the next queued read as the filling one. Frames that arrived since the last read
// ended are dropped once there may be one.
template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::begin_read(time::instant now) noexcept {
  io::op_id id{};
  slot* op = rx_q_.front(id);
  if (op == nullptr || op->payload.cancel || op->payload.epoch != epoch_)
    return false;
  rx_q_.pop();
  active_ = op;
  active_id_ = id;
  op->payload.discontinuity = std::exchange(rx_gap_, false);
  if (!rx_on()) {
    cs_ |= pcm_regs::cs_rxon;
    wr(pcm_regs::cs, cs_);
  } else if (now >= rx_idle_ + frames_time(1)) {
    drain_rx();
    op->payload.discontinuity = true;
    ++stats_.overruns;
  }
  rx_deadline_ = now + bound();
  return true;
}

// Empties the FIFO and clears its error. The status that shows it empty also says whether
// the next word begins a frame.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::drain_rx() noexcept {
  using namespace pcm_regs;
  std::uint32_t status = 0;
  // Bounded: a FIFO that fills as fast as it is read is left to the next RXERR.
  for (std::uint32_t i = 0; i < 4 * pcm_fifo_words; ++i) {
    status = rd(cs);
    if ((status & cs_rxd) == 0)
      break;
    (void)rd(fifo);
  }
  wr(cs, cs_ | cs_rxerr);
  rx_skip_ = layout_.frame_words == 2 && (status & cs_rxsync) == 0;
}

// Moves what the FIFO holds into the filling read, at most what it still wants.
template <regs::bus B, time::clock Clock, std::size_t Depth>
void pcm_controller<B, Clock, Depth>::take_words() noexcept {
  using namespace pcm_regs;
  detail::pcm_payload& p = active_->payload;
  const auto out = active_->buffer.spare();
  // Bounded: words that arrive as fast as they are read wait for the next poll.
  for (std::uint32_t i = 0; i < 2 * pcm_fifo_words && p.done < p.words; ++i) {
    if ((rd(cs) & cs_rxd) == 0)
      return;
    const std::uint32_t word = rd(fifo);
    if (std::exchange(rx_skip_, false))
      continue;
    if (layout_.packed) {
      i2s::store_sample(out, 2 * p.done, 16, static_cast<std::int32_t>(word));
      i2s::store_sample(out, 2 * p.done + 1, 16, static_cast<std::int32_t>(word >> 16));
    } else {
      i2s::store_sample(out, p.done, stream_.sample_bits, static_cast<std::int32_t>(word));
    }
    ++p.done;
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth>
bool pcm_controller<B, Clock, Depth>::complete_rx(i2s::error why) noexcept {
  slot* op = std::exchange(active_, nullptr);
  detail::pcm_payload& p = op->payload;
  if (p.done % layout_.frame_words != 0)
    rx_skip_ = true; // a cancel within a frame: the rest of it is nobody's
  p.transferred = filled_bytes(p);
  op->buffer.commit(p.transferred);
  rx_idle_ = clock_->now();
  rx_q_.complete(active_id_, detail::pcm_result(why));
  return true;
}

} // namespace vtr::bcm2835
