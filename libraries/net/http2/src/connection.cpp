// The HTTP/2 connection state machine (RFC 9113; priorities RFC 9218). See connection.hpp.
// Here: construction, memory, the streams' records, resets and errors. Input is in
// connection_receive.cpp, field blocks in connection_headers.cpp, output in connection_send.cpp.
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/detail/supply.hpp>

namespace vtr::http2 {

connection::connection(const config& cfg, stats& s, alloc::page_supply* memory) noexcept
    : cfg_(&cfg), memory_(memory), stats_(&s),
      // The peer may use 4096 octets until our SETTINGS is acknowledged (RFC 9113 6.5.2),
      // then header_table_size: the table may grow to the larger.
      dec_table_(memory, std::max<std::uint32_t>(cfg.header_table_size, 4096), 4096),
      enc_table_(memory, cfg.encoder_table_size, 4096), dec_(dec_table_, 4096),
      enc_(cfg.encoder_table_size == 0 ? nullptr : &enc_table_),
      next_local_stream_(cfg.side == role::client ? 1 : 2), reset_left_(cfg.reset_budget),
      control_left_(cfg.control_frame_budget) {
  if (!cfg.valid()) {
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

connection::~connection() {
  while (stream_record* const s = streams_.any())
    drop(*s);
  while (reset_first_ != nullptr)
    forget_oldest_reset();
  give_block();
  release_fields();
}

// --- memory -----------------------------------------------------------------------------

void* connection::take(std::size_t bytes) noexcept {
  return detail::take_block(memory_, bytes, alignof(std::max_align_t));
}

void connection::give(void* block, std::size_t bytes) noexcept {
  detail::give_block(memory_, block, bytes, alignof(std::max_align_t));
}

// --- streams ----------------------------------------------------------------------------

const stream_record* connection::find(std::uint32_t id) const noexcept {
  const stream_record* s = streams_.find(id);
  return s != nullptr && s->state != stream_state::idle_prioritized ? s : nullptr;
}

stream_record* connection::begin_stream(std::uint32_t id) noexcept {
  if (streams_.size() >= cfg_->max_concurrent_streams)
    return nullptr;
  auto* const s = ::new (take(sizeof(stream_record))) stream_record;
  s->id = id;
  s->send_window = peer_initial_window_;
  s->recv_window = local_initial_window_;
  streams_.insert(*s);
  return s;
}

void connection::close(stream_record& s) noexcept {
  closed_[closed_at_] = s.id;
  closed_at_ = (closed_at_ + 1) % recent_closes;
  if (cfg_->side == role::server && s.response_done) {
    // A stream finished normally earns back one reset (decision 0048).
    if (reset_left_ < cfg_->reset_budget)
      ++reset_left_;
    progress();
  }
  // Each pays for its part of a walk (may_walk), however it ended: it was more work than that.
  if (streams_ended_ != no_limit)
    ++streams_ended_;
  drop(s);
}

void connection::drop(stream_record& s) noexcept {
  if (s.armed())
    leave_line(s);
  if (s.linked())
    windows_owed_.erase(s);
  streams_.erase(s);
  std::destroy_at(&s);
  give(&s, sizeof s);
}

std::uint32_t connection::active_streams() const noexcept {
  return streams_.size() - static_cast<std::uint32_t>(lines_[only_prioritized].size());
}

std::int64_t connection::send_window(std::uint32_t stream) const noexcept {
  const stream_record* s = find(stream);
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

void connection::end_remote(stream_record& s) noexcept {
  if (s.state == stream_state::half_closed_local) {
    close(s);
    return;
  }
  s.state = stream_state::half_closed_remote;
  if (s.linked())
    windows_owed_.erase(s); // no more DATA comes on it
}

void connection::end_local(stream_record& s) noexcept {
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

void connection::owe_window(stream_record& s) noexcept {
  if (!s.linked() && s.recv_unacked >= std::max<std::uint32_t>(1, local_initial_window_ / 2) &&
      (s.state == stream_state::open || s.state == stream_state::half_closed_local))
    windows_owed_.push_back(s);
}

// --- streams that we reset --------------------------------------------------------------

bool connection::recently_reset(std::uint32_t id) const noexcept {
  return resets_.find(id) != nullptr;
}

void connection::owe_reset(std::uint32_t id, error_code e) noexcept {
  if (reset_record* const before = resets_.find(id)) {
    if (before->owed)
      return;
    resets_.erase(*before); // it stays in the chain, for its turn to go
    before->id = 0;
  }
  auto* const r = ::new (take(sizeof(reset_record))) reset_record{.id = id, .code = e};
  (reset_last_ != nullptr ? reset_last_->next : reset_first_) = r;
  reset_last_ = r;
  if (resets_owed_++ == 0)
    reset_owed_first_ = r;
  resets_.insert(*r);
  ++resets_held_;
  ++stats_->resets_sent;
  if (reset_ping_ == asking::no && resets_held_ > resets_kept + resets_before_ping)
    reset_ping_ = asking::owed;
  const std::uint32_t most = std::min(cfg_->max_concurrent_streams, resets_most);
  if (resets_held_ > most + resets_kept + resets_before_ping && !reset_first_->owed)
    forget_oldest_reset();
}

void connection::forget_oldest_reset() noexcept {
  reset_record* const r = reset_first_;
  reset_first_ = r->next;
  if (reset_first_ == nullptr)
    reset_last_ = nullptr;
  if (r->id != 0)
    resets_.erase(*r);
  --resets_held_;
  if (resets_asked_ != 0)
    --resets_asked_;
  give(r, sizeof *r);
}

void connection::resets_were_read() noexcept {
  while (resets_asked_ != 0 && resets_held_ > resets_kept)
    forget_oldest_reset();
  resets_asked_ = 0;
  reset_ping_ = resets_held_ > resets_kept + resets_before_ping ? asking::owed : asking::no;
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

event connection::stream_fail(std::uint32_t id, error_code e) noexcept {
  ++stats_->stream_errors;
  // MadeYouReset (CVE-2025-8671): a reset the peer's frame makes us send on a stream it
  // opened whose response has not ended (open, or half closed by the peer) spends
  // reset_budget as the peer's own reset does, so that the requests it has us start and
  // abandon stay bounded whoever sends the RST_STREAM.
  bool spends = false;
  if (stream_record* s = streams_.find(id)) {
    spends = cfg_->side == role::server &&
             (s->state == stream_state::open || s->state == stream_state::half_closed_remote);
    drop(*s);
  }
  if (resets_owed_ >= resets_before_ping) {
    ++stats_->reset_floods;
    return fail(error_code::enhance_your_calm);
  }
  owe_reset(id, e);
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

bool connection::may_walk() noexcept {
  const std::uint32_t over = streams_.size();
  if (over <= walk_unpaid)
    return true;
  if (streams_ended_ >= over) {
    streams_ended_ -= over;
    return true;
  }
  if (walks_left_ == 0) {
    ++stats_->walk_floods;
    return false;
  }
  --walks_left_;
  return true;
}

} // namespace vtr::http2
