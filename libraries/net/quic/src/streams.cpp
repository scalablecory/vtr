// The QUIC connection's streams as the application uses them (RFC 9000 2 to 4): writing,
// reading, the ends of both directions, and when a stream's slot is free again. Opening
// streams and the frames that the peer sends for them are in connection.cpp.
#include <algorithm>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

std::size_t connection::writable(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s || s->fin ||
      (s->tx_state != detail::send_state::ready && s->tx_state != detail::send_state::send))
    return 0;
  return s->tx.room();
}

std::expected<std::size_t, stream_error>
connection::write(stream_id id, std::span<const std::byte> data, io::write_option opt) noexcept {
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
  if (cfg_.send_rings != nullptr && data.size() > s->tx.room())
    s->grow(*cfg_.send_rings, cfg_.max_datagram_size);
  const std::size_t n = s->tx.write(data);
  if (n < data.size())
    s->was_blocked = true;
  s->tx_state = detail::send_state::send;
  if (opt != io::write_option::none)
    s->flush = true;
  if (opt == io::write_option::flush_and_shutdown_write && n == data.size()) {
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
  if (n)
    on_app_read(*s, n);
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
  }
  return {};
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
  s.shrink();
  s.used = false;
}

} // namespace vtr::quic
