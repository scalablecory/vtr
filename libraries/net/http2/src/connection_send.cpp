// The HTTP/2 connection's output (RFC 9113 6, 8; RFC 9218): the control frames it owes,
// field blocks, DATA within the flow-control windows, resets, GOAWAY and the choice of the
// next stream to send on. See connection.hpp.
#include <algorithm>
#include <cstring>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/detail/fields.hpp>

namespace vtr::http2 {

using namespace detail;

// --- output -----------------------------------------------------------------------------

bool connection::wants_control() const noexcept {
  return settings_owed_ || conn_window_owed_ || settings_acks_owed_ || pings_owed_ ||
         resets_owed_ || goaway_owed_ || goaway_ping_owed_ || windows_owed_ ||
         (!failed_ && conn_unacked_ >= std::max<std::uint32_t>(1, cfg_->connection_window / 2));
}

bool connection::control_due() const noexcept {
  return pings_owed_ >=
             std::min(cfg_->max_pending_pings, static_cast<std::uint32_t>(pings_.size())) ||
         settings_acks_owed_ >= cfg_->max_pending_settings_acks ||
         resets_owed_ >= resets_owed_bound;
}

std::size_t connection::write_control(std::span<std::byte> out) noexcept {
  held_ = false; // the caller writes: receive() stops again at a bound
  std::size_t n = 0;
  const auto room = [&](std::size_t k) { return out.size() - n >= k; };
  if (settings_owed_) {
    // A client's preface is the magic, then its SETTINGS (3.4).
    const std::size_t magic = cfg_->side == role::client ? client_preface.size() : 0;
    setting s[8];
    std::size_t k = 0;
    if (cfg_->header_table_size != 4096)
      s[k++] = {setting_id::header_table_size, cfg_->header_table_size};
    if (cfg_->side == role::client)
      s[k++] = {setting_id::enable_push, 0};
    s[k++] = {setting_id::max_concurrent_streams, static_cast<std::uint32_t>(st_.streams.size())};
    if (cfg_->initial_window_size != default_window)
      s[k++] = {setting_id::initial_window_size, cfg_->initial_window_size};
    if (cfg_->max_frame_size != min_max_frame_size)
      s[k++] = {setting_id::max_frame_size, cfg_->max_frame_size};
    s[k++] = {setting_id::max_header_list_size, cfg_->max_header_list_size};
    s[k++] = {setting_id::no_rfc7540_priorities, 1};
    if (!room(magic + frame_header_size + 6 * k))
      return n;
    for (std::size_t i = 0; i < magic; ++i)
      out[n + i] = static_cast<std::byte>(client_preface[i]);
    n += magic;
    n += write_settings(out.data() + n, {s, k});
    settings_owed_ = false;
    ++settings_unacked_;
    // A larger stream window is honoured from now: the peer may send under it before its
    // ACK reaches us (RFC 9113 6.5.3). A smaller one waits for the ACK (on_settings).
    if (cfg_->initial_window_size > local_initial_window_)
      set_local_window(cfg_->initial_window_size);
  }
  if (conn_window_owed_) {
    if (!room(13))
      return n;
    n += write_window_update(out.data() + n, 0, cfg_->connection_window - default_window);
    conn_window_owed_ = false;
  }
  for (; settings_acks_owed_; --settings_acks_owed_) {
    if (!room(9))
      return n;
    n += write_settings_ack(out.data() + n);
  }
  while (pings_owed_) {
    if (!room(17))
      return n;
    std::byte opaque[8];
    std::memcpy(opaque, pings_[0].data(), 8);
    n += write_ping(out.data() + n, opaque, true);
    for (std::uint32_t i = 1; i < pings_owed_; ++i)
      pings_[i - 1] = pings_[i];
    --pings_owed_;
  }
  const auto ring = static_cast<std::uint32_t>(st_.resets.size());
  for (; resets_owed_; --resets_owed_) { // the oldest owed first
    if (!room(13))
      return n;
    const reset_record& r = st_.resets[(reset_next_ + ring - resets_owed_) % ring];
    n += write_rst_stream(out.data() + n, r.stream, r.code);
  }
  if (!failed_) {
    if (conn_unacked_ >= std::max<std::uint32_t>(1, cfg_->connection_window / 2)) {
      if (!room(13))
        return n;
      n += write_window_update(out.data() + n, 0, conn_unacked_);
      conn_recv_ += conn_unacked_;
      conn_unacked_ = 0;
    }
    if (windows_owed_) {
      const std::uint32_t half = std::max<std::uint32_t>(1, local_initial_window_ / 2);
      for (auto& s : st_.streams) {
        if (s.id == 0 || s.recv_unacked < half ||
            (s.state != stream_state::open && s.state != stream_state::half_closed_local))
          continue;
        if (!room(13))
          return n;
        n += write_window_update(out.data() + n, s.id, s.recv_unacked);
        s.recv_window += s.recv_unacked;
        s.recv_unacked = 0;
      }
      windows_owed_ = false;
    }
  }
  if (goaway_owed_) {
    if (!room(17))
      return n;
    n += write_goaway(out.data() + n, goaway_last_, goaway_code_);
    goaway_owed_ = false;
  }
  if (goaway_ping_owed_ && !goaway_owed_ && !failed_) { // after the first GOAWAY: its ACK
    if (!room(17))                                      // comes after the peer read it
      return n;
    n += write_ping(out.data() + n, goaway_ping, false);
    goaway_ping_owed_ = false;
  }
  return n;
}

std::size_t connection::headers_bound(const header_list& h) const noexcept {
  std::size_t blk = hpack::encoder::max_begin_size + h.prepared.size();
  for (const auto& f : h.pseudo)
    blk += hpack::encoder::max_field_size(f.name, f.value);
  for (const auto& f : h.fields)
    blk += hpack::encoder::max_field_size(f.name, f.value);
  return blk + frame_header_size * (blk / peer_max_frame_ + 1);
}

std::expected<std::size_t, send_error> connection::encode_block(std::uint32_t stream,
                                                                const header_list& h,
                                                                bool end_stream,
                                                                std::span<std::byte> out) noexcept {
  if (out.size() < headers_bound(h))
    return std::unexpected(send_error::no_room);
  for (const auto& f : h.pseudo) {
    if (f.name.size() < 2 || f.name[0] != ':' || !valid_name(f.name.substr(1)) ||
        !valid_value(f.value))
      return std::unexpected(send_error::invalid_field);
  }
  for (const auto& f : h.fields) {
    // Names are lowercased by the encoder (8.2.1); what we send is checked as what we
    // receive: valid values (8.2.1), no connection-specific fields, TE only "trailers"
    // (8.2.2).
    if (f.name.empty() || !token(f.name) || !valid_value(f.value))
      return std::unexpected(send_error::invalid_field);
    char lower_name[24] = {};
    if (f.name.size() < sizeof lower_name) {
      for (std::size_t i = 0; i < f.name.size(); ++i)
        lower_name[i] = field_coding::lower(f.name[i]);
      const std::string_view n(lower_name, f.name.size());
      if (connection_specific(n) || (n == "te" && f.value != "trailers"))
        return std::unexpected(send_error::invalid_field);
    }
  }
  std::byte* blk = out.data() + frame_header_size;
  std::size_t len = enc_.begin_block(blk);
  for (const auto& f : h.pseudo)
    len += enc_.encode(blk + len, f.name, f.value, hpack::indexing::without);
  if (!h.prepared.empty()) {
    std::memcpy(blk + len, h.prepared.data(), h.prepared.size());
    len += h.prepared.size();
  }
  for (const auto& f : h.fields)
    len += enc_.encode(blk + len, f.name, f.value, hpack::indexing::incremental);
  // HEADERS then CONTINUATION frames of at most the peer's frame size (4.3, 6.10): the
  // fragments after the first move up to make room for their frame headers.
  const std::size_t mf = peer_max_frame_;
  const std::size_t frames = len == 0 ? 1 : (len + mf - 1) / mf;
  for (std::size_t k = frames - 1; k >= 1; --k) {
    const std::size_t src = frame_header_size + k * mf;
    const std::size_t sz = std::min(mf, len - k * mf);
    const std::size_t dst = src + frame_header_size * k;
    std::memmove(out.data() + dst, out.data() + src, sz);
    write_frame_header(out.data() + dst - frame_header_size,
                       {static_cast<std::uint32_t>(sz), frame_type::continuation,
                        k + 1 == frames ? flags::end_headers : std::uint8_t{0}, stream});
  }
  std::uint8_t fl = end_stream ? flags::end_stream : 0;
  if (frames == 1)
    fl |= flags::end_headers;
  write_frame_header(
      out.data(), {static_cast<std::uint32_t>(std::min(mf, len)), frame_type::headers, fl, stream});
  return len + frame_header_size * frames;
}

std::expected<std::size_t, send_error>
connection::write_headers(std::uint32_t stream, const header_list& h, bool end_stream,
                          std::span<std::byte> out) noexcept {
  if (failed_)
    return std::unexpected(send_error::failed);
  stream_slot* s = slot(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_remote))
    return std::unexpected(send_error::not_writable);
  auto n = encode_block(stream, h, end_stream, out);
  if (n && end_stream)
    end_local(*s);
  return n;
}

std::expected<std::size_t, send_error> connection::write_request(const header_list& h,
                                                                 bool end_stream,
                                                                 std::span<std::byte> out,
                                                                 std::uint32_t& stream) noexcept {
  if (failed_)
    return std::unexpected(send_error::failed);
  if (cfg_->side != role::client)
    return std::unexpected(send_error::not_writable);
  if (peer_goaway_ || next_local_stream_ > max_stream_id || active_streams() >= peer_max_streams_)
    return std::unexpected(send_error::refused);
  if (out.size() < headers_bound(h))
    return std::unexpected(send_error::no_room);
  stream_slot* s = new_slot(next_local_stream_);
  if (!s)
    return std::unexpected(send_error::refused);
  s->state = stream_state::open;
  s->send_window = peer_initial_window_;
  s->recv_window = local_initial_window_;
  for (const auto& f : h.pseudo)
    if (f.name == ":method" && f.value == "HEAD")
      s->head_request = true;
  auto n = encode_block(s->id, h, end_stream, out);
  if (!n) {
    *s = {};
    return n;
  }
  stream = s->id;
  next_local_stream_ += 2;
  ++stats_->streams_opened;
  if (end_stream)
    end_local(*s);
  return n;
}

data_written connection::write_data(std::uint32_t stream, std::span<const std::byte> data,
                                    bool end_stream, std::span<std::byte> out) noexcept {
  data_written r;
  if (failed_)
    return r;
  stream_slot* s = slot(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_remote))
    return r;
  const std::uint8_t urgency = s->prio.urgency;
  const bool incremental = s->prio.incremental;
  for (;;) {
    if (out.size() - r.written < frame_header_size)
      break;
    const std::int64_t window = std::min(conn_send_, s->send_window);
    std::size_t n = data.size() - r.taken;
    n = std::min<std::size_t>(n, static_cast<std::size_t>(std::max<std::int64_t>(window, 0)));
    n = std::min<std::size_t>(n, peer_max_frame_);
    n = std::min(n, out.size() - r.written - frame_header_size);
    const bool last = r.taken + n == data.size();
    if (n == 0 && !(end_stream && last))
      break;
    const std::uint8_t fl = end_stream && last ? flags::end_stream : 0;
    std::byte* p = out.data() + r.written;
    write_frame_header(p, {static_cast<std::uint32_t>(n), frame_type::data, fl, stream});
    if (n)
      std::memcpy(p + frame_header_size, data.data() + r.taken, n);
    conn_send_ -= static_cast<std::int64_t>(n);
    s->send_window -= static_cast<std::int64_t>(n);
    r.taken += n;
    r.written += frame_header_size + n;
    if (fl) {
      r.ended = true;
      break;
    }
  }
  if (r.written == 0)
    return r;
  if (r.taken)
    progress();
  // The other kind is preferred next at this urgency (RFC 9218 starvation).
  if (incremental)
    prefer_incremental_ = static_cast<std::uint8_t>(prefer_incremental_ & ~(1u << urgency));
  else
    prefer_incremental_ = static_cast<std::uint8_t>(prefer_incremental_ | (1u << urgency));
  s->served = ++served_counter_;
  s->pending = s->pending > r.taken ? s->pending - r.taken : 0;
  if (r.ended)
    end_local(*s);
  return r;
}

void connection::reset(std::uint32_t stream, error_code code) noexcept {
  if (failed_)
    return;
  if (stream_slot* s = slot(stream)) {
    if (code == error_code::no_error && s->state == stream_state::half_closed_local)
      s->response_done = true;
    close(*s);
  }
  if (!queue_reset(stream, code)) {
    ++stats_->reset_floods;
    (void)fail(error_code::enhance_your_calm);
  }
}

void connection::shutdown(error_code code) noexcept {
  if (code != error_code::no_error) {
    (void)fail(code);
    return;
  }
  if (goaway_sent_ || failed_)
    return;
  if (cfg_->side == role::server && !goaway_first_) {
    // RFC 9113 6.8: a GOAWAY of 2^31-1 first, so streams the client opens meanwhile are
    // still served, and a PING; the final GOAWAY at its ACK (on_ping) or a second call.
    goaway_first_ = true;
    goaway_ping_owed_ = true;
    goaway_owed_ = true;
    goaway_code_ = error_code::no_error;
    goaway_last_ = max_stream_id;
    return;
  }
  final_goaway();
}

void connection::final_goaway() noexcept {
  goaway_sent_ = true;
  goaway_owed_ = true;
  goaway_ping_owed_ = false;
  goaway_code_ = error_code::no_error;
  goaway_last_ = last_peer_stream_;
}

void connection::set_pending(std::uint32_t stream, std::uint64_t bytes, bool end) noexcept {
  if (stream_slot* s = slot(stream)) {
    s->pending = bytes;
    s->want_end = end;
  }
}

std::uint32_t connection::next_stream() const noexcept {
  const stream_slot* best_ni[8] = {};
  const stream_slot* best_inc[8] = {};
  int top = 8;
  for (const auto& s : st_.streams) {
    if (s.id == 0 || (s.state != stream_state::open && s.state != stream_state::half_closed_remote))
      continue;
    const bool can =
        (s.pending > 0 && s.send_window > 0 && conn_send_ > 0) || (s.pending == 0 && s.want_end);
    if (!can)
      continue;
    const int u = s.prio.urgency;
    if (u < top)
      top = u;
    if (s.prio.incremental) {
      if (!best_inc[u] || s.served < best_inc[u]->served ||
          (s.served == best_inc[u]->served && s.id < best_inc[u]->id))
        best_inc[u] = &s;
    } else if (!best_ni[u] || s.id < best_ni[u]->id) {
      best_ni[u] = &s;
    }
  }
  if (top == 8)
    return 0;
  if (best_ni[top] && best_inc[top])
    return ((prefer_incremental_ >> top) & 1) ? best_inc[top]->id : best_ni[top]->id;
  return best_ni[top] ? best_ni[top]->id : best_inc[top]->id;
}

} // namespace vtr::http2
