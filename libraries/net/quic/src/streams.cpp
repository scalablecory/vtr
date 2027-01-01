// The QUIC connection's streams as the application uses them (RFC 9000 2 to 4): opening, writing,
// reading, the ends of both directions, and which slot a stream has and until when. The frames
// that the peer sends for them are in connection.cpp.
#include <algorithm>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

detail::stream_slot* connection::find_stream(stream_id id) noexcept {
  for (auto& s : mem_.streams)
    if (s.used && s.id == id)
      return &s;
  return nullptr;
}

const detail::stream_slot* connection::find_stream(stream_id id) const noexcept {
  for (const auto& s : mem_.streams)
    if (s.used && s.id == id)
      return &s;
  return nullptr;
}

std::size_t connection::free_slots() const noexcept {
  std::size_t n = 0;
  for (const auto& s : mem_.streams)
    n += !s.used;
  return n;
}

detail::stream_slot* connection::new_slot(stream_id id) noexcept {
  const auto slot = std::ranges::find(mem_.streams, false, &detail::stream_slot::used);
  if (slot == mem_.streams.end())
    return nullptr;
  slot->clear();
  slot->used = true;
  slot->id = id;
  slot->rx_limit = slot->rx.cap;
  return &*slot;
}

std::expected<stream_id, stream_error> connection::open_stream(stream_kind k) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed)
    return std::unexpected(stream_error::connection_closed);
  if (!complete_)
    return std::unexpected(stream_error::not_ready);
  const bool uni = k == stream_kind::uni;
  std::uint64_t& count = uni ? next_local_uni_ : next_local_bidi_;
  const std::uint64_t limit = uni ? peer_max_uni_ : peer_max_bidi_;
  if (count >= limit) {
    // STREAMS_BLOCKED once per limit (19.14), however often the application asks.
    std::uint64_t& at = uni ? streams_blocked_uni_at_ : streams_blocked_bidi_at_;
    if (at != limit) {
      at = limit;
      (uni ? streams_blocked_uni_pending_ : streams_blocked_bidi_pending_) = true;
    }
    return std::unexpected(stream_error::limit);
  }
  // Slots the peer may still claim stay free.
  const std::uint64_t peer_open_bidi = next_peer_bidi_ - peer_closed_bidi_;
  const std::uint64_t peer_open_uni = next_peer_uni_ - peer_closed_uni_;
  const std::uint64_t reserved =
      (cfg_.max_streams_bidi > peer_open_bidi ? cfg_.max_streams_bidi - peer_open_bidi : 0) +
      (cfg_.max_streams_uni > peer_open_uni ? cfg_.max_streams_uni - peer_open_uni : 0);
  if (free_slots() <= reserved)
    return std::unexpected(stream_error::limit);
  const stream_id id = first_stream(role_, k) + 4 * count;
  auto* s = new_slot(id);
  if (!s)
    return std::unexpected(stream_error::limit);
  ++count;
  s->tx_state = detail::send_state::ready;
  s->rx_state = uni ? detail::recv_state::none : detail::recv_state::recv;
  s->tx_limit =
      uni ? peer_tp_.initial_max_stream_data_uni : peer_tp_.initial_max_stream_data_bidi_remote;
  return id;
}

detail::stream_slot* connection::peer_stream(stream_id id, transport_error& err) noexcept {
  err = transport_error::no_error;
  const bool uni = is_uni(id);
  const std::uint64_t index = stream_index(id);
  if (is_local(id, role_)) {
    const std::uint64_t opened = uni ? next_local_uni_ : next_local_bidi_;
    if (index >= opened) {
      err = transport_error::stream_state_error; // a stream we have not opened (19.8)
      return nullptr;
    }
    return find_stream(id);
  }
  std::uint64_t& next = uni ? next_peer_uni_ : next_peer_bidi_;
  const std::uint64_t limit = uni ? local_max_uni_ : local_max_bidi_;
  if (index >= limit) {
    err = transport_error::stream_limit_error; // 4.6
    return nullptr;
  }
  if (index < next)
    return find_stream(id); // null: closed, the frame is ignored
  // Opening a stream opens the lower ones of its type (3.2).
  detail::stream_slot* s = nullptr;
  while (next <= index) {
    const stream_id nid = (next << 2) | (id & 3);
    s = new_slot(nid);
    if (!s) {
      err = transport_error::internal_error; // cannot happen: the limit counts slots
      return nullptr;
    }
    s->rx_state = detail::recv_state::recv;
    s->tx_state = uni ? detail::send_state::none : detail::send_state::ready;
    s->tx_limit = uni ? 0 : peer_tp_.initial_max_stream_data_bidi_local;
    s->ev_opened = true;
    ++next;
  }
  owe_streams(uni);
  return s;
}

std::size_t connection::writable(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s || s->fin ||
      (s->tx_state != detail::send_state::ready && s->tx_state != detail::send_state::send))
    return 0;
  return s->tx.room();
}

std::uint64_t connection::unsent(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s || s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return 0;
  return s->tx.end - s->tx.next + (s->fin_pending ? 1 : 0);
}

std::expected<std::size_t, stream_error>
connection::write(stream_id id, std::span<const std::byte> data, io::write_mode mode) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed)
    return std::unexpected(stream_error::connection_closed);
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return std::unexpected(stream_error::reset);
  if (s->fin)
    return std::unexpected(stream_error::finished);
  grow_ring(*s, data.size());
  if (s->tx.mem == nullptr && !data.empty() &&
      (mem_.pools == nullptr || !(this->*pooled().take_write_ring)(*s, data.size()))) {
    ++stats_.no_memory;
    return std::unexpected(stream_error::no_memory);
  }
  if (s->tx.base == s->tx.end)
    ring_moved(s, instant::max()); // from here on it waits for the peer
  const std::size_t n = s->tx.write(data);
  s->cut = n < data.size();
  s->was_blocked |= s->cut;
  s->tx_state = detail::send_state::send;
  if (mode.level() != io::more || mode.ends()) {
    s->flush = true;
    if (!s->cut)
      s->promised = static_cast<std::uint32_t>(s->tx.end - s->tx.next);
  }
  if (mode.ends() && n == data.size()) {
    s->fin = true;
    s->fin_at = s->tx.end;
    s->fin_pending = true;
  }
  return n;
}

void connection::on_app_read(detail::stream_slot& s, std::size_t n) noexcept {
  rx_consumed_ += n;
  const std::uint64_t window = s.rx.cap;
  const std::uint64_t limit = s.rx.read + window;
  if (s.rx_state == detail::recv_state::recv && limit - s.rx_limit >= window / 2) {
    s.rx_limit = limit;
    s.max_data_pending = true;
  }
  if (rx_consumed_ + cfg_.max_data - rx_max_data_ >= cfg_.max_data / 2) {
    rx_max_data_ = rx_consumed_ + cfg_.max_data;
    max_data_pending_ = true;
  }
}

std::expected<std::size_t, stream_error> connection::read(stream_id id, std::span<std::byte> out,
                                                          bool& fin) noexcept {
  fin = false;
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->rx_state == detail::recv_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->rx_state == detail::recv_state::reset_recvd ||
      s->rx_state == detail::recv_state::reset_read) {
    s->rx_state = detail::recv_state::reset_read;
    maybe_free(*s);
    return std::unexpected(stream_error::reset);
  }
  const std::size_t n = s->rx.consume(out);
  if (n) {
    on_app_read(*s, n);
    ring_moved(s, instant::max());
    give(*s, detail::ring_end::read);
  }
  if (s->rx_state == detail::recv_state::data_recvd && s->rx.read == s->final_size) {
    s->rx_state = detail::recv_state::data_read;
    fin = true;
    maybe_free(*s);
  } else if (s->rx_state == detail::recv_state::data_read) {
    fin = true;
  }
  return n;
}

std::expected<void, stream_error> connection::reset_stream(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::data_recvd ||
      s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return {};
  s->tx_state = detail::send_state::reset_sent;
  s->reset_code = code;
  s->reset_pending = true;
  s->fin_pending = false;
  s->tx.lost.clear();
  s->blocked_pending = false;
  give(*s, detail::ring_end::send_over);
  return {};
}

std::expected<void, stream_error> connection::stop_sending(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->rx_state == detail::recv_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->rx_state == detail::recv_state::recv || s->rx_state == detail::recv_state::size_known) {
    s->stop_code = code;
    s->stop_pending = true;
  } else if (s->rx_state == detail::recv_state::data_recvd) {
    const std::size_t unread = s->rx.contiguous(); // all there is, and nobody will ask for it
    s->rx.skip(unread);
    on_app_read(*s, unread);
    give(*s, detail::ring_end::read);
    s->ev_readable = false;
    s->rx_state = detail::recv_state::data_read;
    maybe_free(*s);
  }
  return {};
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
  fail(transport_error::internal_error); // ring_for did not see what the frame needs
  return false;
}

void connection::maybe_free(detail::stream_slot& s) noexcept {
  using detail::recv_state;
  using detail::send_state;
  const bool tx_done = s.tx_state == send_state::none || s.tx_state == send_state::data_recvd ||
                       s.tx_state == send_state::reset_recvd;
  const bool rx_done = s.rx_state == recv_state::none || s.rx_state == recv_state::data_read ||
                       s.rx_state == recv_state::reset_read;
  if (!tx_done || !rx_done || s.reset_pending || s.stop_pending)
    return;
  if (!is_local(s.id, role_)) {
    const bool uni = is_uni(s.id);
    ++(uni ? peer_closed_uni_ : peer_closed_bidi_);
    credit_since_ = std::min(credit_since_, now_);
    owe_streams(uni);
  }
  give(s, detail::ring_end::stream_over);
  s.shrink(); // back to the storage's ring, where it has one
  s.used = false;
}

} // namespace vtr::quic
