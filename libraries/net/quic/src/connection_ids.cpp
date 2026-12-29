// The QUIC connection's IDs (RFC 9000 5.1): those it issues, those that the peer issued, and
// their retirement. Which of them a path uses is in connection.cpp.
#include <algorithm>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

bool connection::issue_cid() noexcept {
  if (cfg_.local_cid_length == 0 || state_ == conn_state::closing ||
      state_ == conn_state::draining || state_ == conn_state::closed)
    return false;
  std::size_t live = 0;
  for (const auto& c : local_cids_)
    live += c.live;
  const std::uint64_t limit =
      std::min<std::uint64_t>(peer_tp_.active_connection_id_limit, max_local_cids);
  if (live >= limit)
    return false;
  if (cids_issued_ >= cfg_.cid_budget) {
    ++stats_.cid_budget_exhausted;
    return false;
  }
  for (auto& c : local_cids_) {
    if (c.live)
      continue;
    if (!make_cid(c.cid))
      return false;
    c.live = true;
    c.announce = true;
    c.seq = next_local_seq_++;
    reset_token(c.cid.bytes(), c.token);
    ++cids_issued_;
    ++stats_.cids_issued;
    return true;
  }
  return false;
}

bool connection::on_new_connection_id(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::new_connection_id);
  // A peer that uses zero-length IDs cannot issue more (19.15).
  if (peer_initial_scid_.empty()) {
    fail(transport_error::protocol_violation, ft);
    return false;
  }
  for (const auto& c : peer_cids_) {
    if (!c.live)
      continue;
    const bool same_seq = c.seq == f.sequence;
    const bool same_cid = c.cid == f.cid;
    if (same_seq && same_cid && (!c.has_token || c.token == f.reset_token))
      return true; // a repeat
    if (same_seq || same_cid) {
      fail(transport_error::protocol_violation, ft);
      return false;
    }
  }
  auto queue_retire = [&](std::uint64_t seq) -> bool {
    if (!track_retire(seq)) {
      // More retirements unacknowledged than we track (5.1.2 allows the error).
      fail(transport_error::connection_id_limit_error, ft);
      return false;
    }
    return true;
  };
  // Already retired, by an earlier Retire Prior To or by us: retired again, not used
  // (19.15).
  if (f.sequence < peer_retire_prior_to_ || peer_retired_.contains(f.sequence))
    return queue_retire(f.sequence);
  if (f.retire_prior_to > peer_retire_prior_to_) {
    peer_retire_prior_to_ = f.retire_prior_to;
    peer_retired_.remove_below(peer_retire_prior_to_);
    for (auto& c : peer_cids_) {
      if (c.live && c.seq < peer_retire_prior_to_) {
        c.live = false;
        if (!queue_retire(c.seq))
          return false;
      }
    }
  }
  std::size_t live = 0, slot = peer_cids_.size();
  for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
    if (peer_cids_[i].live)
      ++live;
    else if (slot == peer_cids_.size())
      slot = i;
  }
  if (live >= cfg_.active_connection_id_limit || slot == peer_cids_.size()) {
    fail(transport_error::connection_id_limit_error, ft);
    return false;
  }
  auto& c = peer_cids_[slot];
  c = peer_cid{};
  c.live = true;
  c.seq = f.sequence;
  c.cid = f.cid;
  c.has_token = true;
  c.token = f.reset_token;
  // A path whose ID was retired moves to a live one.
  for (auto& pa : paths_) {
    if (!pa.live || peer_cids_[pa.peer_cid].live)
      continue;
    for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
      if (peer_cids_[i].live && !peer_cids_[i].used) {
        pa.peer_cid = i;
        peer_cids_[i].used = true;
        break;
      }
    }
  }
  return true;
}

bool connection::track_retire(std::uint64_t seq) noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].seq == seq) {
      retires_[i].queued = true;
      return true;
    }
  if (retire_count_ == retires_.size())
    return false;
  retires_[retire_count_++] = retirement{seq, true};
  return true;
}

bool connection::retire_owed() const noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].queued)
      return true;
  return false;
}

void connection::on_retire_acked(std::uint64_t seq) noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i) {
    if (retires_[i].seq != seq)
      continue;
    for (std::size_t j = i + 1; j < retire_count_; ++j)
      retires_[j - 1] = retires_[j];
    --retire_count_;
    return;
  }
}

void connection::on_retire_lost(std::uint64_t seq) noexcept {
  // Sent again while unacknowledged; an entry already gone was acknowledged in another
  // packet. Never a new entry, so a loss cannot overflow the table.
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].seq == seq)
      retires_[i].queued = true;
}

bool connection::retire_peer_cid(std::size_t i) noexcept {
  auto& c = peer_cids_[i];
  if (!c.live)
    return true;
  if (!track_retire(c.seq))
    return false;
  c.live = false;
  if (c.seq >= peer_retire_prior_to_)
    peer_retired_.add_merge(c.seq, c.seq + 1);
  return true;
}

bool connection::on_retire_connection_id(const frame& f, std::span<const std::byte> dcid) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::retire_connection_id);
  // 19.16: a sequence number we never sent, or the ID this packet came to, is an error;
  // so is any retirement when we use zero-length IDs.
  if (cfg_.local_cid_length == 0 || f.sequence >= next_local_seq_) {
    fail(transport_error::protocol_violation, ft);
    return false;
  }
  for (auto& c : local_cids_) {
    if (!c.live || c.seq != f.sequence)
      continue;
    if (c.cid == dcid) {
      fail(transport_error::protocol_violation, ft);
      return false;
    }
    c.live = false;
    c.announce = false;
    (void)issue_cid();
    return true;
  }
  return true; // already retired
}

} // namespace vtr::quic
