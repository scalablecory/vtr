// The QUIC connection's memory on demand (connection_memory.hpp): the handshake's buffer, a
// ring for each stream that a packet brings bytes for, and what goes back when.
#include <algorithm>
#include <new>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t app = static_cast<std::size_t>(level::application);
} // namespace

static_assert(alignof(detail::handshake_block) <= buffer_pool::alignment);
static_assert(sizeof(packet_key) <= 8192 && alignof(packet_key) <= buffer_pool::alignment);

bool connection::take_handshake_memory() noexcept {
  if (mem_.handshakes == nullptr || block_ != nullptr)
    return true;
  vtr::lease buffer = mem_.handshakes->try_acquire();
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

void connection::give_handshake_memory() noexcept {
  if (block_ == nullptr)
    return;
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
  block_->~handshake_block(); // wipes the keys
  block_ = nullptr;
  handshake_.reset();
}

bool connection::take_ring_for(const frame& f, bool& out_taken) noexcept {
  detail::stream_slot* slot = find_stream(f.stream);
  if (slot != nullptr) {
    const bool reads = slot->rx_state == detail::recv_state::recv ||
                       slot->rx_state == detail::recv_state::size_known;
    if (!reads || slot->rx.mem != nullptr || f.offset + f.data.size() <= slot->rx.read)
      return true;
  } else {
    // A stream that the packet opens: a free slot keeps the ring for it (new_slot).
    const bool uni = is_uni(f.stream);
    const std::uint64_t index = stream_index(f.stream);
    if (is_local(f.stream, role_) || index < (uni ? next_peer_uni_ : next_peer_bidi_) ||
        index >= (uni ? local_max_uni_ : local_max_bidi_))
      return true; // closed, or an error that its frame will give
    for (auto& s : mem_.streams) {
      if (s.used)
        continue;
      if (s.rx_ring.empty())
        slot = slot == nullptr ? &s : slot;
      else if (s.id == f.stream)
        return true;
    }
    if (slot == nullptr)
      return true;
    slot->clear();
    slot->id = f.stream;
  }
  if (!slot->take_receive_ring(*mem_.rings))
    return false;
  out_taken = true;
  return true;
}

bool connection::take_rings_for(level at, std::span<const std::byte> payload,
                                bool& out_taken) noexcept {
  if (mem_.rings == nullptr || at != level::application)
    return true;
  reader r(payload);
  while (!r.empty()) {
    frame f;
    if (parse_frame(r, f) != transport_error::no_error)
      return true; // the connection fails at it, whatever came before
    bool there = true;
    if (f.type == frame_type::stream && !f.data.empty()) {
      there = take_ring_for(f, out_taken);
    } else if (f.type == frame_type::crypto && spaces_[app].crx.mem == nullptr &&
               f.offset + f.data.size() > spaces_[app].crx.read) {
      crypto_rx_ = mem_.rings->try_acquire();
      spaces_[app].crx.mem = crypto_rx_.storage();
      there = !crypto_rx_.empty();
      out_taken |= there;
    }
    if (!there) {
      give_idle_rings();
      return false;
    }
  }
  if (out_taken)
    refused_first_ = instant::max();
  return true;
}

bool connection::kept(detail::recv_buffer::insert_result r) noexcept {
  using enum detail::recv_buffer::insert_result;
  if (r == ok)
    return true;
  if (r == no_room) {
    ++stats_.range_overflows;
    dropped_fragment_ = true;
    return true;
  }
  fail(transport_error::internal_error); // take_rings_for did not see what the frame needs
  return false;
}

void connection::give_idle_rings() noexcept {
  for (auto& s : mem_.streams)
    s.give_receive_ring();
  give_crypto_ring();
}

void connection::give_crypto_ring() noexcept {
  if (crypto_rx_.empty() || !spaces_[app].crx.have.empty())
    return;
  spaces_[app].crx.mem = nullptr;
  crypto_rx_.reset();
}

void connection::give_ticket_ring() noexcept {
  auto& crypto = spaces_[app].ctx;
  if (crypto_tx_.empty() || crypto.base != crypto.end)
    return;
  crypto.mem = nullptr;
  crypto_tx_.reset();
}

void connection::ring_refused(instant now) noexcept {
  ++stats_.no_memory;
  if (cfg_.ring_timeout == duration::zero())
    return;
  if (refused_first_ == instant::max() || now - refused_last_ >= cfg_.ring_timeout)
    refused_first_ = now;
  refused_last_ = now;
  if (now - refused_first_ >= cfg_.ring_timeout)
    fail(transport_error::internal_error);
}

void connection::keep_previous_key() noexcept {
  if (prev_read_ == nullptr) {
    if (mem_.rings == nullptr) {
      prev_read_ = mem_.previous_key;
    } else if (mem_.rings->buffer_size() >= sizeof(packet_key)) {
      prev_ring_ = mem_.rings->try_acquire();
      if (!prev_ring_.empty())
        prev_read_ = ::new (static_cast<void*>(prev_ring_.storage())) packet_key;
    }
  }
  if (prev_read_ != nullptr)
    *prev_read_ = std::move(app_read_);
}

void connection::drop_previous_key() noexcept {
  prev_read_expiry_ = instant::max();
  if (prev_read_ == nullptr)
    return;
  prev_read_->clear();
  if (!prev_ring_.empty()) {
    prev_read_->~packet_key();
    prev_ring_.reset();
  }
  prev_read_ = nullptr;
}

void connection::settle_memory() noexcept {
  if (mem_.rings == nullptr)
    return;
  const bool closed = state_ == conn_state::closed;
  if (closed || (spaces_[0].discarded && spaces_[1].discarded))
    give_handshake_memory();
  if (!closed && state_ != conn_state::closing && state_ != conn_state::draining)
    return;
  // Nothing is sent any more but the close.
  for (auto& s : mem_.streams) {
    s.drop_send_ring();
    if (closed)
      s.rx.have.clear();
  }
  spaces_[app].ctx.mem = nullptr;
  crypto_tx_.reset();
  if (closed) {
    spaces_[app].crx.have.clear();
    give_idle_rings();
  }
}

} // namespace vtr::quic
