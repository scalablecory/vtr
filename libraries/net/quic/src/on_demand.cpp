// The QUIC connection's memory on demand (connection_memory.hpp): the handshake's buffer, a
// ring for each stream that a packet brings bytes for, and what goes back when. Only a program
// that makes a connection_pools links it: its constructor names the calls (over_pools) through
// which a connection comes here.
#include <algorithm>
#include <new>
#include <vtr/crypto/bytes.hpp>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t app = static_cast<std::size_t>(level::application);
} // namespace

static_assert(alignof(detail::handshake_block) <= buffer_pool::alignment);
static_assert(sizeof(packet_key) <= 8192 && alignof(packet_key) <= buffer_pool::alignment);

const detail::pooled_calls connection::over_pools{
    .begin = &connection::begin_over_pools,
    .take_handshake = &connection::take_handshake_block,
    .give_handshake = &connection::give_handshake_block,
    .take_receive_ring = &connection::take_receive_ring,
    .take_write_ring = &connection::take_write_ring,
    .give_rings = &connection::give_rings,
    .grow = &connection::grow_over_pools,
    .take_ticket_ring = &connection::take_ticket_ring,
    .give_ticket_ring = &connection::give_ticket_ring,
    .give_crypto_ring = &connection::give_crypto_ring,
    .count_rings = &connection::count_rings,
    .ring_moved = &connection::note_progress,
    .time_rings = &connection::time_rings,
    .keep_key = &connection::take_key_ring,
    .drop_key = &connection::give_key_ring,
    .settle = &connection::settle_rings,
};

connection_pools::connection_pools(buffer_pool& rings, buffer_pool& handshakes) noexcept
    : calls_(connection::over_pools), rings_(rings), handshakes_(handshakes) {}

void connection::begin_over_pools() noexcept {
  VTR_ASSERT(mem_.holder != nullptr && mem_.holder->moved.size() == mem_.streams.size());
  mem_.holder->of = this;
  const std::uint32_t size = mem_.pools->rings_.buffer_size();
  spaces_[app].ctx.reset(nullptr, size);
  spaces_[app].crx.reset(nullptr, size);
  for (auto& s : mem_.streams) {
    s.tx.reset(nullptr, size);
    s.rx.reset(nullptr, size);
  }
}

bool connection::take_handshake_block() noexcept {
  vtr::lease buffer = mem_.pools->handshakes_.try_acquire();
  if (buffer.empty())
    return false;
  VTR_ASSERT(buffer.capacity() >= handshake_memory(1024));
  block_ = ::new (static_cast<void*>(buffer.storage())) detail::handshake_block;
  std::byte* ring = buffer.storage() + sizeof(detail::handshake_block);
  const auto each =
      static_cast<std::uint32_t>((buffer.capacity() - sizeof(detail::handshake_block)) / 4);
  for (std::size_t i = 0; i < 2; ++i) {
    space& s = spaces_[i];
    s.ring = block_->sent[i];
    s.ack_only = block_->ack_only[i];
    s.read = &block_->keys.read[i];
    s.write = &block_->keys.write[i];
    s.ctx.reset(ring, each);
    s.crx.reset(ring + each, each);
    ring += 2 * std::size_t{each};
  }
  handshake_ = std::move(buffer);
  return true;
}

void connection::give_handshake_block() noexcept {
  for (std::size_t i = 0; i < 2; ++i) {
    space& s = spaces_[i];
    s.discarded = true;
    s.ring = {};
    s.ack_only = {};
    s.head = s.count = s.ack_only_head = s.ack_only_count = 0;
    s.read = s.write = nullptr;
    s.ctx.reset(nullptr, 0);
    s.crx.reset(nullptr, 0);
  }
  block_->~handshake_block();
  block_ = nullptr;
  crypto::wipe({handshake_.storage(), handshake_.capacity()}); // the messages too
  handshake_.reset();
}

bool connection::take_receive_ring(bool behind_gap, detail::recv_buffer& rx,
                                   vtr::lease& hold) noexcept {
  // Bytes behind a gap hold their ring until the gap is filled, so they do not take the last
  // one: it stays for bytes that can be read at once, after which it is free again. Else the
  // rings could all wait for bytes whose packets need another one.
  hold = take_ring(behind_gap);
  rx.mem = hold.storage();
  ring_missing_ |= hold.empty();
  return !hold.empty();
}

vtr::lease connection::take_ring(bool leave_one) noexcept {
  vtr::lease got = mem_.pools->ring(*mem_.holder, now_, leave_one);
  if (!got.empty())
    count_rings(1);
  return got;
}

void connection::count_rings(int more) noexcept {
  detail::ring_holder& holder = *mem_.holder;
  holder.rings += static_cast<std::uint32_t>(more);
  if (holder.rings == 0) {
    if (holder.armed())
      mem_.pools->holders_.erase(holder);
  } else if (more > 0 && !holder.armed() && cfg_.ring_timeout != duration::zero()) {
    holder.when = now_ + cfg_.ring_timeout;
    mem_.pools->holders_.insert(holder);
  }
}

void connection::give_rings(detail::stream_slot& s, detail::ring_end why) noexcept {
  using enum detail::ring_end;
  const unsigned had = s.shared_rings();
  if (why == acknowledged)
    s.give_send_ring();
  if (why == send_over || why == stream_over)
    s.drop_send_ring();
  if (why == read || why == stream_over)
    s.give_receive_ring();
  count_rings(static_cast<int>(s.shared_rings()) - static_cast<int>(had));
}

void connection::grow_over_pools(detail::stream_slot& s) noexcept {
  const unsigned had = s.shared_rings();
  s.grow(*cfg_.send_rings, cfg_.max_datagram_size);
  count_rings(static_cast<int>(s.shared_rings()) - static_cast<int>(had));
}

bool connection::take_write_ring(detail::stream_slot& s, std::size_t bytes) noexcept {
  const bool one_way = s.rx_state == detail::recv_state::none;
  const auto small = [&]() noexcept {
    for (detail::small_ring& ring : mem_.small_rings)
      if (!ring.taken)
        return s.small = s.take_send_ring(ring.take());
    return false;
  };
  if (one_way && bytes <= detail::small_ring::size && small())
    return true;
  return s.take_send_ring(take_ring(false)) || (one_way && small());
}

void connection::note_progress(const detail::stream_slot* s, instant when) noexcept {
  if (s == nullptr)
    mem_.holder->crypto_moved = when;
  else
    mem_.holder->moved[static_cast<std::size_t>(s - mem_.streams.data())] = when;
  mem_.holder->untimed |= when == instant::max();
}

void connection::time_rings(instant now) noexcept {
  if (!mem_.holder->untimed)
    return;
  mem_.holder->untimed = false;
  for (instant& moved : mem_.holder->moved)
    moved = std::min(moved, now);
}

instant connection::ring_deadline(instant now) noexcept {
  time_rings(now);
  instant oldest =
      crypto_tx_.empty() && crypto_rx_.empty() ? instant::max() : mem_.holder->crypto_moved;
  for (std::size_t i = 0; i < mem_.streams.size(); ++i)
    if (mem_.streams[i].shared_rings() != 0)
      oldest = std::min(oldest, mem_.holder->moved[i]);
  return oldest + cfg_.ring_timeout;
}

void connection::give_way(instant now) noexcept {
  now_ = std::max(now_, now);
  fail(transport_error::internal_error);
  for (auto& s : mem_.streams)
    s.rx.have.clear();
  spaces_[app].crx.have.clear();
  settle_rings();
  give_idle_rings();
  if (seat_.owner != nullptr)
    seat_.owner->wants_turn(seat_);
}

vtr::lease connection_pools::free_ring(bool leave_one) noexcept {
  vtr::lease got = rings_.try_acquire();
  if (leave_one && rings_.try_acquire().empty())
    got.reset();
  return got;
}

vtr::lease connection_pools::ring(detail::ring_holder& asks, instant now, bool leave_one) noexcept {
  now_ = std::max(now_, now);
  vtr::lease got = free_ring(leave_one);
  if (got.empty() && make_room(asks))
    got = free_ring(leave_one);
  return got;
}

bool connection_pools::make_room(const detail::ring_holder& asks) noexcept {
  // A holder's time in the queue may be too early, never too late: it is set right when it
  // is up. So the steps are few for each time that passes, and those of one call have a bound:
  // the next call goes on.
  constexpr int most_steps = 8;
  for (int i = 0; i < most_steps && holders_.next() <= now_; ++i) {
    detail::ring_holder& first = *holders_.first();
    const instant due = first.of->ring_deadline(now_);
    if (due != first.when) { // also when it is over: another one's may have been so for longer
      holders_.move(first, due);
      continue;
    }
    if (&first == &asks)
      return false;
    first.of->give_way(now_); // with its last ring it leaves the queue
    ++gave_way_;
    return true;
  }
  return false;
}

void connection::give_idle_rings() noexcept {
  for (auto& s : mem_.streams)
    give_rings(s, detail::ring_end::read);
  if (!crypto_rx_.empty())
    give_crypto_ring();
}

void connection::give_crypto_ring() noexcept {
  if (!spaces_[app].crx.have.empty())
    return;
  spaces_[app].crx.mem = nullptr;
  crypto_rx_.reset();
  count_rings(-1);
}

bool connection::take_ticket_ring() noexcept {
  crypto_tx_ = take_ring(false);
  spaces_[app].ctx.mem = crypto_tx_.storage();
  stats_.no_memory += crypto_tx_.empty();
  note_progress(nullptr, now_);
  return !crypto_tx_.empty();
}

void connection::give_ticket_ring() noexcept {
  auto& crypto = spaces_[app].ctx;
  note_progress(nullptr, now_);
  if (crypto.base != crypto.end)
    return;
  crypto.mem = nullptr;
  crypto_tx_.reset();
  count_rings(-1);
}

void connection::take_key_ring() noexcept {
  if (mem_.pools->rings_.buffer_size() < sizeof(packet_key))
    return;
  prev_ring_ = mem_.pools->rings_.try_acquire();
  if (!prev_ring_.empty())
    prev_read_ = ::new (static_cast<void*>(prev_ring_.storage())) packet_key;
}

void connection::give_key_ring() noexcept {
  prev_read_->~packet_key();
  prev_ring_.reset();
}

void connection::settle_rings() noexcept {
  const bool closed = state_ == conn_state::closed;
  if (closed || (spaces_[0].discarded && spaces_[1].discarded))
    give_handshake_memory();
  if (!closed && state_ != conn_state::closing && state_ != conn_state::draining)
    return;
  // Nothing is sent any more but the close.
  for (auto& s : mem_.streams) {
    give_rings(s, detail::ring_end::send_over);
    if (closed)
      s.rx.have.clear();
  }
  spaces_[app].ctx.mem = nullptr;
  if (!crypto_tx_.empty()) {
    crypto_tx_.reset();
    count_rings(-1);
  }
  if (closed) {
    spaces_[app].crx.have.clear();
    give_idle_rings();
  }
}

} // namespace vtr::quic
