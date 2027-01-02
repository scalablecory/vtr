// The QUIC connection's streams as the application uses them (RFC 9000 2 to 4): opening, writing,
// reading, the ends of both directions, how many a peer may open, and how long a stream has its
// record. The frames that the peer sends for them are in connection.cpp.
#include <algorithm>
#include <utility>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

detail::stream_slot& connection::new_stream(stream_id id) noexcept {
  auto& s = *detail::take_record<detail::stream_slot>();
  s.id = id;
  s.rx_limit = stream_window_;
  if (mem_.pools == nullptr) {
    VTR_ASSERT(free_rings_ != nullptr); // both sides' limits count them
    s.rings = free_rings_;
    free_rings_ = s.rings->next;
    --free_ring_count_;
    s.tx.reset(s.rings->tx.data(), static_cast<std::uint32_t>(s.rings->tx.size()));
    s.rx.reset(s.rings->rx.data(), stream_window_);
  } else {
    s.tx.reset(nullptr, stream_window_);
    s.rx.reset(nullptr, stream_window_);
  }
  streams_.insert(s);
  return s;
}

void connection::drop_stream(detail::stream_slot& s) noexcept {
  if (static_cast<detail::event_hook&>(s).linked())
    events_.erase(s);
  if (static_cast<detail::owed_hook&>(s).linked())
    owed_.erase(s);
  if (s.turn != detail::data_turn::none)
    waiting(s.turn).erase(s);
  if (s.held_as != detail::hold::none)
    held_[static_cast<std::size_t>(s.held_as)].erase(s);
  unsettled_[is_uni(s.id)] -= s.unsettled;
  streams_.erase(s);
  if (s.rings != nullptr) {
    s.rings->next = free_rings_;
    free_rings_ = s.rings;
    ++free_ring_count_;
  }
  detail::give_record(&s);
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
  if (mem_.pools == nullptr) {
    // The storage's rings that the peer may still claim stay free.
    const std::uint64_t bidi = peer_streams(false), unis = peer_streams(true);
    const std::uint64_t reserved =
        (cfg_.max_streams_bidi > bidi ? cfg_.max_streams_bidi - bidi : 0) +
        (cfg_.max_streams_uni > unis ? cfg_.max_streams_uni - unis : 0);
    if (free_ring_count_ <= reserved)
      return std::unexpected(stream_error::limit);
  }
  const stream_id id = first_stream(role_, k) + 4 * count;
  auto& s = new_stream(id);
  ++count;
  s.tx_state = detail::send_state::ready;
  s.rx_state = uni ? detail::recv_state::none : detail::recv_state::recv;
  s.tx_limit =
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
    return streams_.find(id);
  }
  std::uint64_t& next = uni ? next_peer_uni_ : next_peer_bidi_;
  const std::uint64_t limit = uni ? local_max_uni_ : local_max_bidi_;
  if (index >= limit) {
    err = transport_error::stream_limit_error; // 4.6
    return nullptr;
  }
  auto& passed = passed_[uni];
  if (index < next) {
    if (detail::stream_slot* const s = streams_.find(id); s != nullptr)
      return s;
    detail::passed_stream* const p = passed.find(id);
    if (p == nullptr)
      return nullptr; // closed, the frame is ignored
    passed.erase(*p);
    detail::give_record(p);
  }
  // Opening a stream opens the lower ones of its type (3.2), each of which the peer's credit has
  // paid for: no more wait here than it may have streams.
  for (; next < index; ++next)
    passed.insert(*detail::take_record<detail::passed_stream>((next << 2) | (id & 3)));
  next = std::max(next, index + 1);
  detail::stream_slot& s = new_stream(id);
  s.rx_state = detail::recv_state::recv;
  s.tx_state = uni ? detail::send_state::none : detail::send_state::ready;
  s.tx_limit = uni ? 0 : peer_tp_.initial_max_stream_data_bidi_local;
  s.ev_opened = true;
  touch(s);
  owe_streams(uni);
  return &s;
}

std::uint64_t connection::peer_streams(bool uni) const noexcept {
  return (uni ? next_peer_uni_ - peer_closed_uni_ : next_peer_bidi_ - peer_closed_bidi_) -
         passed_[uni].size();
}

// How many streams a peer may have open, as far as it has been told or will be next. Without a
// limit it is told so many ahead that one which opens more and more never waits for its next.
std::uint64_t connection::streams_ahead_of(bool uni) const noexcept {
  const std::uint64_t limit = uni ? cfg_.max_streams_uni : cfg_.max_streams_bidi;
  if (limit != no_stream_limit)
    return limit;
  const std::uint64_t live = peer_streams(uni);
  return std::max(streams_ahead, live - std::min(live, idle_streams(uni)));
}

std::uint64_t connection::idle_streams(bool uni) const noexcept {
  return outlived_[uni] + (uni ? 0 : reset_unacknowledged_);
}

void connection::works_for(stream_id id, bool works) noexcept {
  detail::stream_slot* const s = streams_.find(id);
  if (s == nullptr || is_local(id, role_))
    return;
  s->worked_for = works;
  settle(*s);
}

std::uint64_t connection::streams_allowed(bool uni) const noexcept {
  const std::uint64_t told = uni ? local_max_uni_ : local_max_bidi_;
  const std::uint64_t ahead = streams_ahead_of(uni);
  std::uint64_t allowed = 0;
  if ((uni ? cfg_.max_streams_uni : cfg_.max_streams_bidi) != no_stream_limit)
    allowed = (uni ? peer_closed_uni_ : peer_closed_bidi_) + ahead;
  else // by those that it used: one passed over costs it nothing, nor do the idle ones
    allowed = (uni ? next_peer_uni_ : next_peer_bidi_) - passed_[uni].size() + ahead -
              std::min(ahead, idle_streams(uni));
  return std::max(told, std::min(allowed, max_streams_limit));
}

void connection::owe_streams(bool uni) noexcept {
  const std::uint64_t told = uni ? local_max_uni_ : local_max_bidi_;
  const std::uint64_t left = told - (uni ? next_peer_uni_ : next_peer_bidi_);
  if (streams_allowed(uni) > told &&
      (2 * left < streams_ahead_of(uni) || (uni ? peer_blocked_uni_ : peer_blocked_bidi_)))
    (uni ? max_streams_uni_pending_ : max_streams_bidi_pending_) = true;
}

// The peer may have opened streams that it has sent nothing on yet, so its word counts.
void connection::on_streams_blocked(const frame& f) noexcept {
  const bool uni = f.type == frame_type::streams_blocked_uni;
  if (f.value < (uni ? local_max_uni_ : local_max_bidi_))
    return; // it crossed the MAX_STREAMS that ends it
  (uni ? peer_blocked_uni_ : peer_blocked_bidi_) = true;
  owe_streams(uni);
}

std::size_t connection::writable(stream_id id) const noexcept {
  const auto* s = streams_.find(id);
  if (!s || s->fin ||
      (s->tx_state != detail::send_state::ready && s->tx_state != detail::send_state::send))
    return 0;
  return s->tx.room();
}

std::uint64_t connection::unsent(stream_id id) const noexcept {
  const auto* s = streams_.find(id);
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
  auto* s = streams_.find(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return std::unexpected(stream_error::reset);
  if (s->fin)
    return std::unexpected(stream_error::finished);
  if (cfg_.send_rings != nullptr && data.size() > s->tx.room())
    s->grow(*cfg_.send_rings, cfg_.max_datagram_size);
  if (s->tx.mem == nullptr && !data.empty())
    (this->*pooled().take_write_ring)(*s, data.size());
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
  touch(*s);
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
  auto* s = streams_.find(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->rx_state == detail::recv_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->rx_state == detail::recv_state::reset_recvd ||
      s->rx_state == detail::recv_state::reset_read) {
    s->rx_state = detail::recv_state::reset_read;
    settle(*s);
    return std::unexpected(stream_error::reset);
  }
  const std::size_t n = s->rx.consume(out);
  if (n) {
    on_app_read(*s, n);
    s->give_receive_ring();
  }
  if (s->rx_state == detail::recv_state::data_recvd && s->rx.read == s->final_size) {
    s->rx_state = detail::recv_state::data_read;
    fin = true;
  } else if (s->rx_state == detail::recv_state::data_read) {
    fin = true;
  }
  if (n != 0 || fin)
    settle(*s);
  return n;
}

std::expected<void, stream_error> connection::reset_stream(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = streams_.find(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::data_recvd ||
      s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return {};
  s->tx_state = detail::send_state::reset_sent;
  reset_unacknowledged_ += !is_local(id, role_);
  s->reset_code = code;
  s->reset_pending = true;
  s->fin_pending = false;
  s->tx.lost.clear();
  s->blocked_pending = false;
  s->drop_send_ring();
  touch(*s);
  return {};
}

std::expected<void, stream_error> connection::stop_sending(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = streams_.find(id);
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
    s->give_receive_ring();
    s->ev_readable = false;
    s->rx_state = detail::recv_state::data_read;
  }
  settle(*s);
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

void connection::settle(detail::stream_slot& s) noexcept {
  using detail::recv_state;
  using detail::send_state;
  const bool tx_done = s.tx_state == send_state::none || s.tx_state == send_state::data_recvd ||
                       s.tx_state == send_state::reset_recvd;
  const bool rx_done = s.rx_state == recv_state::none || s.rx_state == recv_state::data_read ||
                       s.rx_state == recv_state::reset_read;
  if (!tx_done || !rx_done || s.ev_acknowledged)
    return touch(s); // a RESET_STREAM or STOP_SENDING still owed then has nothing left to end
  if (s.worked_for) {
    outlived_[is_uni(s.id)] += !std::exchange(s.outlived, true);
    return touch(s);
  }
  const stream_id id = s.id;
  outlived_[is_uni(id)] -= s.outlived;
  drop_stream(s);
  if (!is_local(id, role_)) {
    const bool uni = is_uni(id);
    ++(uni ? peer_closed_uni_ : peer_closed_bidi_);
    credit_since_ = std::min(credit_since_, now_);
    owe_streams(uni);
  }
}

} // namespace vtr::quic
