// The HTTP/2 connection state machine (RFC 9113; priorities RFC 9218). See connection.hpp.
// Here: construction, the stream table and errors. Input is in connection_receive.cpp,
// field blocks in connection_headers.cpp, output in connection_send.cpp.
#include <algorithm>
#include <cstring>
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

connection::connection(const config& cfg, storage_view st, stats& s) noexcept
    : cfg_(&cfg), st_(st), stats_(&s),
      // The peer may use 4096 octets until our SETTINGS is acknowledged (RFC 9113 6.5.2),
      // then header_table_size: the table may grow to the larger.
      dec_table_(st.memory, std::max<std::uint32_t>(cfg.header_table_size, 4096), 4096),
      enc_table_(st.encoder_table, st.encoder_slots, 4096), dec_(dec_table_, 4096),
      enc_(st.encoder_table.empty() ? nullptr : &enc_table_),
      next_local_stream_(cfg.side == role::client ? 1 : 2), reset_left_(cfg.reset_budget),
      control_left_(cfg.control_frame_budget) {
  // The places past the limit are never used: all that counts streams looks at `streams`.
  st_.streams =
      st.streams.first(std::min<std::size_t>(st.streams.size(), cfg.max_concurrent_streams));
  for (auto& x : st_.streams)
    x = {};
  for (auto& x : st_.resets)
    x = {};
  if (!cfg.valid() || st.resets.size() < st.streams.size() + resets_owed_bound) {
    // Failed from the start: nothing is owed, so nothing is written.
    failed_ = true;
    settings_owed_ = false;
    ++stats_->connection_errors;
    return;
  }
  if (cfg.connection_window > default_window) {
    conn_window_owed_ = true;
    conn_recv_ = cfg.connection_window;
  }
  preface_done_ = cfg.side == role::client; // only a server reads a preface
}

// --- stream table -----------------------------------------------------------------------

stream_slot* connection::slot(std::uint32_t id) noexcept {
  if (id == 0)
    return nullptr;
  for (auto& s : places())
    if (s.id == id)
      return &s;
  return nullptr;
}

const stream_slot* connection::find(std::uint32_t id) const noexcept {
  if (id == 0)
    return nullptr;
  for (const auto& s : places())
    if (s.id == id && s.state != stream_state::idle_prioritized)
      return &s;
  return nullptr;
}

stream_slot* connection::new_slot(std::uint32_t id) noexcept {
  while (places_used_ != 0 && st_.streams[places_used_ - 1].id == 0)
    --places_used_;
  stream_slot* free = nullptr;
  for (auto& s : places())
    if (s.id == 0) {
      free = &s;
      break;
    }
  if (free == nullptr) {
    if (places_used_ == st_.streams.size())
      return nullptr;
    free = &st_.streams[places_used_++];
  }
  *free = {};
  free->id = id;
  return free;
}

void connection::close(stream_slot& s) noexcept {
  closed_[closed_at_] = s.id;
  closed_at_ = (closed_at_ + 1) % recent_closes;
  if (cfg_->side == role::server && s.response_done) {
    // A stream finished normally earns back one reset (decision 0048).
    if (reset_left_ < cfg_->reset_budget)
      ++reset_left_;
    progress();
  }
  empty(s);
}

void connection::empty(stream_slot& s) noexcept {
  if (s.after != 0)
    leave_line(s);
  s = {};
}

std::uint32_t connection::active_streams() const noexcept {
  std::uint32_t n = 0;
  for (const auto& s : places())
    n += s.id != 0 && s.state != stream_state::idle_prioritized ? 1 : 0;
  return n;
}

std::int64_t connection::send_window(std::uint32_t stream) const noexcept {
  const stream_slot* s = find(stream);
  if (!s)
    return 0;
  return std::min(conn_send_, s->send_window);
}

bool connection::peer_initiated(std::uint32_t id) const noexcept {
  return (id % 2 == 1) == (cfg_->side == role::server);
}

bool connection::idle(std::uint32_t id) const noexcept {
  return peer_initiated(id) ? id > last_peer_stream_ : id >= next_local_stream_;
}

bool connection::recently_reset(std::uint32_t id) const noexcept {
  return std::any_of(st_.resets.begin(), st_.resets.end(),
                     [id](const reset_record& r) { return r.stream == id; });
}

void connection::end_remote(stream_slot& s) noexcept {
  if (s.state == stream_state::half_closed_local)
    close(s);
  else
    s.state = stream_state::half_closed_remote;
}

void connection::end_local(stream_slot& s) noexcept {
  s.pending = 0;
  s.want_end = false;
  if (s.state == stream_state::half_closed_remote) {
    s.response_done = true;
    close(s);
  } else {
    s.state = stream_state::half_closed_local;
    line_up(s);
  }
}

// --- errors -----------------------------------------------------------------------------

event connection::fail(error_code e) noexcept {
  if (!failed_) {
    failed_ = true;
    goaway_owed_ = true;
    goaway_code_ = e;
    // A second GOAWAY never raises the last stream of the first (6.8).
    goaway_last_ = goaway_sent_ ? std::min(goaway_last_, last_peer_stream_) : last_peer_stream_;
    ++stats_->connection_errors;
  }
  in_block_ = false;
  event ev;
  ev.kind = event_kind::connection_error;
  ev.code = e;
  return ev;
}

bool connection::queue_reset(std::uint32_t id, error_code e) noexcept {
  const auto size = static_cast<std::uint32_t>(st_.resets.size());
  if (resets_owed_ == size)
    return false;
  st_.resets[reset_next_] = {id, e};
  reset_next_ = (reset_next_ + 1) % size;
  ++resets_owed_;
  ++stats_->resets_sent;
  return true;
}

event connection::stream_fail(std::uint32_t id, error_code e) noexcept {
  ++stats_->stream_errors;
  // MadeYouReset (CVE-2025-8671): a reset the peer's frame makes us send on a stream it
  // opened whose response has not ended (open, or half closed by the peer) spends
  // reset_budget as the peer's own reset does, so that the requests it has us start and
  // abandon stay bounded whoever sends the RST_STREAM.
  bool spends = false;
  if (stream_slot* s = slot(id)) {
    spends = cfg_->side == role::server &&
             (s->state == stream_state::open || s->state == stream_state::half_closed_remote);
    empty(*s);
  }
  if (!queue_reset(id, e)) {
    ++stats_->reset_floods;
    return fail(error_code::enhance_your_calm);
  }
  if (spends) {
    if (reset_left_ == 0) {
      ++stats_->rapid_resets;
      return fail(error_code::enhance_your_calm);
    }
    --reset_left_;
  }
  event ev;
  ev.kind = event_kind::stream_error;
  ev.stream = id;
  ev.code = e;
  return ev;
}

bool connection::spend_control() noexcept {
  if (control_left_ == 0) {
    ++stats_->control_floods;
    return false;
  }
  --control_left_;
  return true;
}

} // namespace vtr::http2
