// The QUIC connection's closing and timers: the closing and draining states (RFC 9000
// 10.2), the idle timeout (10.1) and its keep-alive PING (10.1.2), the AEAD limits (RFC
// 9001 6.6), and the timer that runs
// them with path validation's and the loss timer. The rest of the connection is in
// connection.cpp and send.cpp.
#include <algorithm>
#include <utility>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

namespace {
// How long credit for streams waits at most before it gets a packet of its own. The peer may be
// blocked by streams that it has sent nothing on, and be silent; RFC 9000 4.6 forbids to wait
// for its STREAMS_BLOCKED. A client that asks more often than this costs no packet for it.
constexpr duration longest_credit_wait = time::seconds(10);
} // namespace

void connection::fail(transport_error e, std::uint64_t frame_type) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed || state_ == conn_state::idle)
    return;
  close_ = close_info{};
  close_.code = static_cast<std::uint64_t>(e);
  close_.frame = frame_type;
  enter(conn_state::closing);
  close_pending_ = true;
  closed_event_ = true;
  close_deadline_ = now_ + pto() * 3;
}

void connection::close(std::uint64_t app_code, std::span<const std::byte> reason) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed || state_ == conn_state::idle)
    return;
  close_ = close_info{};
  close_.app = true;
  close_.code = app_code;
  close_reason_len_ = std::min(reason.size(), close_reason_.size());
  std::copy_n(reason.begin(), close_reason_len_, close_reason_.begin());
  enter(conn_state::closing);
  close_pending_ = true;
  closed_event_ = true;
  // The closing period starts at the driver's next turn (send or on_timeout), which brings
  // the time: the connection's last event may be long past (10.2: three PTOs from the close).
  close_deadline_ = instant::max();
}

void connection::start_closing_period(instant now) noexcept {
  if (state_ == conn_state::closing && close_deadline_ == instant::max())
    close_deadline_ = now + pto() * 3;
}

bool connection::ping() noexcept {
  if (state_ != conn_state::established)
    return false;
  // A probe owed with nothing ack-eliciting to send goes as a PING.
  spaces_[static_cast<std::size_t>(level::application)].probe = true;
  return true;
}

void connection::on_close_frame(const frame& f, instant now) noexcept {
  close_ = close_info{};
  close_.local = false;
  close_.app = f.type == frame_type::connection_close_app;
  close_.code = f.error_code;
  close_.frame = f.frame_kind;
  enter_draining(now);
}

void connection::enter_draining(instant now) noexcept {
  enter(conn_state::draining);
  close_pending_ = false;
  closed_event_ = true;
  close_deadline_ = now + pto() * 3;
}

std::size_t connection::routing_cids(std::span<connection_id> out) const noexcept {
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return 0;
  std::size_t n = 0;
  for (const auto& c : local_cids_)
    if (c.live && n < out.size())
      out[n++] = c.cid;
  if (role_ == role::server && !confirmed_ && n < out.size())
    out[n++] = initial_dcid_;
  return n;
}

std::size_t connection::closing_datagram(std::span<std::byte> out, instant now) noexcept {
  if (state_ != conn_state::closing)
    return 0;
  close_pending_ = true;
  return send(out, now).size;
}

void connection::finish() noexcept {
  remove_names(); // no datagram is ours any more
  enter(conn_state::closed);
  for (auto& s : spaces_) {
    if (s.read == nullptr)
      continue; // gone before
    s.read->clear();
    s.write->clear();
  }
  next_read_.clear();
  drop_previous_key();
  settle_memory();
}

void connection::keep_previous_key() noexcept {
  if (prev_read_ == nullptr) {
    if (mem_.pools == nullptr)
      prev_read_ = mem_.previous_key;
    else
      (this->*pooled().keep_key)();
  }
  if (prev_read_ != nullptr)
    *prev_read_ = std::move(app_read_);
}

void connection::drop_previous_key() noexcept {
  prev_read_expiry_ = instant::max();
  if (prev_read_ == nullptr)
    return;
  prev_read_->clear();
  if (!prev_ring_.empty())
    (this->*pooled().drop_key)();
  prev_read_ = nullptr;
}

duration connection::idle_period() const noexcept {
  duration d = cfg_.idle_timeout;
  if (peer_tp_applied_ && peer_tp_.max_idle_timeout_ms) {
    const duration p = time::milliseconds(static_cast<std::int64_t>(
        std::min<std::uint64_t>(peer_tp_.max_idle_timeout_ms, std::uint64_t{1} << 40)));
    if (d == duration::zero() || p < d)
      d = p;
  }
  if (d == duration::zero())
    return duration::max();
  const duration floor = pto() * 3;
  return d > floor ? d : floor;
}

void connection::restart_idle(instant now) noexcept { idle_deadline_ = now + idle_period(); }

std::uint64_t connection::confidentiality_limit() const noexcept {
  if (cfg_.confidentiality_limit)
    return cfg_.confidentiality_limit;
  return limits_of(app_write_.suite()).confidentiality;
}

std::uint64_t connection::integrity_limit() const noexcept {
  if (cfg_.integrity_limit)
    return cfg_.integrity_limit;
  return limits_of(app_read_.valid() ? app_read_.suite() : spaces_[1].read->suite()).integrity;
}

bool connection::peer_completed_address_validation() const noexcept {
  return role_ == role::server || handshake_ack_received_ || confirmed_;
}

instant connection::next_timeout() const noexcept {
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return instant::max();
  if (state_ == conn_state::closing || state_ == conn_state::draining) // not started: due now
    return close_deadline_ == instant::max() ? now_ : close_deadline_;
  instant t = std::min({idle_deadline_, loss_timer_, handshake_deadline_});
  for (const auto& s : spaces_)
    if (!s.discarded && !s.ack_pending && s.ack_deadline < t)
      t = s.ack_deadline;
  for (const auto& p : paths_) {
    if (!p.live || !p.challenge_outstanding)
      continue;
    t = std::min({t, p.challenge_deadline, p.challenge_next});
  }
  if (prev_read_ != nullptr)
    t = std::min(t, prev_read_expiry_);
  if (credit_since_ != instant::max())
    t = std::min(t, credit_since_ + longest_credit_wait);
  return t;
}

void connection::on_timeout(instant now) noexcept {
  now_ = now;
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return;
  if (state_ == conn_state::closing || state_ == conn_state::draining) {
    start_closing_period(now);
    if (now >= close_deadline_)
      finish();
    return;
  }
  if (now >= idle_deadline_) {
    close_ = close_info{};
    close_.idle = true;
    closed_event_ = true;
    finish(); // silently (10.1)
    return;
  }
  if (now >= handshake_deadline_) {
    // Silently too: the peer may be a spoofed address.
    close_ = close_info{};
    close_.handshake_timeout = true;
    closed_event_ = true;
    finish();
    return;
  }
  for (auto& s : spaces_) {
    if (!s.discarded && s.ack_deadline <= now) {
      s.ack_pending = true;
      s.ack_deadline = instant::max();
    }
  }
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    auto& pa = paths_[i];
    if (!pa.live || !pa.challenge_outstanding)
      continue;
    if (now >= pa.challenge_deadline) {
      pa.challenge_outstanding = false;
      pa.challenge_pending = false;
      pa.challenge_deadline = instant::max();
      ++stats_.path_failures;
      if (i == active_) {
        // 9.3.2: back to the last validated address, or end the connection silently. From an
        // address that was validated once, only to one whose validation is not going on too:
        // without it the connection stays, and works perhaps, until the peer moves.
        const path* last = nullptr;
        for (const auto& other : paths_)
          if (&other != &pa && other.live && other.verified && other.peer_cid < peer_cids_.size() &&
              !(pa.verified && other.challenge_outstanding) &&
              (last == nullptr || other.inactive_since > last->inactive_since))
            last = &other;
        if (last == nullptr && pa.verified) {
          pa.doubtful = true;
          pa.challenge_began = now;
          continue;
        }
        pa.live = false;
        if (last != nullptr) {
          active_ = static_cast<std::size_t>(last - paths_.data());
          measures_follow(i, active_);
          migrated_event_ = true;
          set_loss_timer(now); // none ran while the new path's limit held us back
        } else {
          close_ = close_info{};
          close_.code = static_cast<std::uint64_t>(transport_error::no_viable_path);
          closed_event_ = true;
          finish();
          return;
        }
      } else {
        pa.live = false;
        migrating_ = false;
      }
      retire_unused_ids();
    } else if (now >= pa.challenge_next) {
      // Another PATH_CHALLENGE, after twice the wait each time (9.4, RFC 9002 6.2.1) until
      // something comes from there (receive); one that could not be sent yet goes on waiting.
      pa.challenge_wait = pa.challenge_wait * 2;
      if (!pa.challenge_pending)
        (void)owe_challenge(pa);
      pa.challenge_next = now + pa.challenge_wait;
    }
  }
  if (prev_read_ != nullptr && now >= prev_read_expiry_)
    drop_previous_key();
  if (credit_since_ <= now - longest_credit_wait) {
    credit_since_ = instant::max(); // once: what is owed goes as soon as a packet may
    max_streams_bidi_pending_ |= streams_allowed(false) > local_max_bidi_;
    max_streams_uni_pending_ |= streams_allowed(true) > local_max_uni_;
  }
  if (now >= loss_timer_)
    on_loss_timer(now);
}

} // namespace vtr::quic
