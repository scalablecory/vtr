// The QUIC connection's rings on demand (connection_memory.hpp): the handshake's buffer, a ring
// for each stream that a packet brings bytes for, and what goes back when. Only a program that
// makes a connection_pools links it: its constructor names the calls (over_pools) through which
// a connection comes here.
#include <new>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t app = static_cast<std::size_t>(level::application);
} // namespace

static_assert(alignof(detail::handshake_block) <= buffer_pool::alignment);

const detail::pooled_calls connection::over_pools{
    .begin = &connection::begin_over_pools,
    .take_handshake = &connection::take_handshake_block,
    .give_handshake = &connection::give_handshake_block,
    .take_receive_ring = &connection::take_receive_ring,
    .take_write_ring = &connection::take_write_ring,
    .take_ticket_ring = &connection::take_ticket_ring,
    .give_ticket_ring = &connection::give_ticket_ring,
    .give_crypto_ring = &connection::give_crypto_ring,
    .settle = &connection::settle_rings,
};

connection_pools::connection_pools(buffer_pool& rings, buffer_pool& handshakes) noexcept
    : calls_(connection::over_pools), rings_(rings), handshakes_(handshakes) {}

vtr::lease connection_pools::ring() noexcept {
  vtr::lease got = rings_.try_acquire();
  if (got.empty())
    vtr::out_of_memory("a QUIC stream's ring", rings_.buffer_size());
  return got;
}

void connection::begin_over_pools() noexcept {
  stream_window_ = mem_.pools->rings_.buffer_size();
  spaces_[app].ctx.reset(nullptr, stream_window_);
  spaces_[app].crx.reset(nullptr, stream_window_);
}

bool connection::take_handshake_block() noexcept {
  vtr::lease buffer = mem_.pools->handshakes_.try_acquire();
  if (buffer.empty())
    return false; // the limit on them (this is no want of memory)
  VTR_ASSERT(buffer.capacity() >= handshake_memory(1024));
  block_ = ::new (static_cast<void*>(buffer.storage())) detail::handshake_block;
  std::byte* ring = buffer.storage() + sizeof(detail::handshake_block);
  const auto each =
      static_cast<std::uint32_t>((buffer.capacity() - sizeof(detail::handshake_block)) / 4);
  for (std::size_t i = 0; i < 2; ++i) {
    space& s = spaces_[i];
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
    forget_sent(s);
    s.read = s.write = nullptr;
    s.ctx.reset(nullptr, 0);
    s.crx.reset(nullptr, 0);
  }
  block_->~handshake_block();
  block_ = nullptr;
  crypto::wipe({handshake_.storage(), handshake_.capacity()}); // the messages too
  handshake_.reset();
}

void connection::take_receive_ring(detail::recv_buffer& rx, vtr::lease& hold) noexcept {
  hold = mem_.pools->ring();
  rx.mem = hold.storage();
}

void connection::take_write_ring(detail::stream_slot& s, std::size_t bytes) noexcept {
  const bool one_way = s.rx_state == detail::recv_state::none;
  s.take_send_ring(one_way && bytes <= detail::small_ring::size ? detail::small_ring::take()
                                                                : mem_.pools->ring());
}

void connection::give_crypto_ring() noexcept {
  if (!spaces_[app].crx.have.empty())
    return;
  spaces_[app].crx.mem = nullptr;
  crypto_rx_.reset();
}

void connection::take_ticket_ring() noexcept {
  crypto_tx_ = mem_.pools->ring();
  spaces_[app].ctx.mem = crypto_tx_.storage();
}

void connection::give_ticket_ring() noexcept {
  auto& crypto = spaces_[app].ctx;
  if (crypto.base != crypto.end)
    return;
  crypto.mem = nullptr;
  crypto_tx_.reset();
}

void connection::settle_rings() noexcept {
  const bool closed = state_ == conn_state::closed;
  if (closed || (spaces_[0].discarded && spaces_[1].discarded))
    give_handshake_memory();
  if (settled_ == state_ ||
      (!closed && state_ != conn_state::closing && state_ != conn_state::draining))
    return;
  settled_ = state_; // the walk is once for each of these states, and not for each datagram
  // Nothing is sent any more but the close.
  streams_.for_each([&](detail::stream_slot& s) {
    s.drop_send_ring();
    if (closed)
      s.rx.have.clear();
    s.give_receive_ring();
  });
  spaces_[app].ctx.mem = nullptr;
  crypto_tx_.reset();
  if (closed) {
    spaces_[app].crx.have.clear();
    give_crypto_ring();
  }
}

} // namespace vtr::quic
