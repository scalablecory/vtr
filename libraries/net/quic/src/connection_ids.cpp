// The QUIC connection's IDs (RFC 9000 5.1): those it issues, those that the peer issued, and
// their retirement, and which of them a new path of the peer's gets.
#include <algorithm>
#include <utility>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

using detail::name_kind;
using answer = detail::seat_owner::answer;

connection::~connection() {
  if (connection_user* const user = std::exchange(user_, nullptr))
    user->connection_gone();
  stand_up();
  if (mem_.holder != nullptr && mem_.holder->rings != 0) // the slots keep theirs a while longer
    (this->*pooled().count_rings)(-static_cast<int>(mem_.holder->rings));
  drop_previous_key();
  give_handshake_memory();
  if (mem_.keys != nullptr) {
    for (packet_key& k : mem_.keys->read)
      k.clear();
    for (packet_key& k : mem_.keys->write)
      k.clear();
  }
}

void connection::sit_down(detail::seat_owner& in, std::uint32_t number) noexcept {
  stand_up();
  seat_.owner = &in;
  seat_.number = number;
  // One that lived before: under another endpoint, or driven by hand. An ID that finds no
  // memory is as if it had been lost.
  if (state_ != conn_state::idle && state_ != conn_state::closed) {
    for (auto& c : local_cids_)
      c.live = c.named =
          c.live && in.add_name(seat_, name_kind::id, c.cid.bytes()) == answer::added;
    if (role_ == role::server && !confirmed_)
      (void)name_first_id(true);
    for (auto& c : peer_cids_)
      name_token(c);
  }
  in.state_changed(seat_);
}

void connection::stand_up() noexcept {
  if (seat_.owner == nullptr)
    return;
  remove_names();
  seat_.owner->leave(seat_);
  seat_.owner = nullptr;
}

void connection::remove_names() noexcept {
  if (seat_.owner == nullptr)
    return;
  // The IDs stay ours: another endpoint can be told of them.
  for (auto& c : local_cids_) {
    if (c.named)
      seat_.owner->remove_name(seat_, name_kind::id, c.cid.bytes());
    c.named = false;
  }
  (void)name_first_id(false);
  for (auto& c : peer_cids_) {
    if (c.named)
      seat_.owner->remove_name(seat_, name_kind::reset_token, c.token);
    c.named = c.unnamed = false;
  }
}

void connection::enter(conn_state s) noexcept {
  state_ = s;
  if (seat_.owner != nullptr)
    seat_.owner->state_changed(seat_);
}

void stateless_reset_token(std::span<const std::byte, 32> key, std::span<const std::byte> cid,
                           std::span<std::byte, reset_token_size> out) noexcept {
  crypto::hmac<crypto::sha256> m(key);
  constexpr char label[] = "vtr quic reset";
  m.update(std::span(reinterpret_cast<const std::byte*>(label), sizeof label - 1));
  m.update(cid);
  auto d = m.finish();
  std::copy_n(d.begin(), reset_token_size, out.begin());
  crypto::wipe(d);
}

void connection::reset_token(std::span<const std::byte> cid,
                             std::span<std::byte, reset_token_size> out) const noexcept {
  stateless_reset_token(cfg_.static_key, cid, out);
}

bool connection::make_cid(connection_id& out) noexcept {
  out.resize(cfg_.local_cid_length);
  if (cfg_.local_cid_length == 0)
    return true;
  return cfg_.entropy.fill(out.data());
}

bool connection::name_first_id(bool on) noexcept {
  if (seat_.owner == nullptr || on == initial_named_)
    return true;
  if (on) {
    const answer told = seat_.owner->add_name(seat_, name_kind::first_id, initial_dcid_.bytes());
    initial_named_ = told == answer::added;
    stats_.no_memory += told == answer::no_memory;
  } else {
    seat_.owner->remove_name(seat_, name_kind::first_id, initial_dcid_.bytes());
    initial_named_ = false;
  }
  return on == initial_named_;
}

bool connection::make_named_cid(local_cid& c) noexcept {
  // With 450,000 IDs of 4 bytes, the shortest allowed, one draw in 10,000 is somebody's.
  for (int draws = 0; draws < 8; ++draws) {
    if (!make_cid(c.cid))
      return false;
    if (seat_.owner == nullptr)
      return true;
    const answer told = seat_.owner->add_name(seat_, name_kind::id, c.cid.bytes());
    c.named = told == answer::added;
    stats_.no_memory += told == answer::no_memory;
    if (told != answer::taken)
      return c.named;
  }
  return false;
}

void connection::name_token(peer_cid& c) noexcept {
  const bool wanted = seat_.owner != nullptr && c.live && c.used && c.has_token;
  if (wanted == c.named)
    return;
  if (wanted) { // without memory its reset is not seen, and the idle timeout ends us
    c.named = seat_.owner->add_name(seat_, name_kind::reset_token, c.token) == answer::added;
    c.unnamed = !c.named;
  } else {
    seat_.owner->remove_name(seat_, name_kind::reset_token, c.token);
    c.named = false;
  }
}

bool connection::check_reset_token(std::span<const std::byte> d) const noexcept {
  if (d.size() < min_stateless_reset)
    return false;
  const auto tail = d.last(reset_token_size);
  bool hit = false;
  for (const auto& c : peer_cids_)
    if (c.live && c.used && c.has_token)
      hit |= crypto::equal(c.token, tail);
  return hit;
}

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
    if (!make_named_cid(c)) {
      cids_owed_ = true;
      return false;
    }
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
    for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
      auto& c = peer_cids_[i];
      if (c.live && c.seq < peer_retire_prior_to_) {
        c.live = false;
        name_token(c);
        for (std::size_t p = 0; p < paths_.size(); ++p)
          if (p != active_ && paths_[p].peer_cid == i)
            paths_[p].peer_cid = peer_cids_.size(); // nothing goes there until it has another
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
  // A path whose ID was retired moves to a live one, perhaps the new one in the same slot. The
  // active one first: it must not go on with the old one (5.1.2), and there may be one only.
  const auto& in_use = peer_cids_[paths_[active_].peer_cid];
  if (!in_use.live || !in_use.used)
    (void)take_peer_cid(active_);
  for (std::size_t p = 0; p < paths_.size(); ++p)
    if (paths_[p].live && paths_[p].peer_cid == peer_cids_.size())
      (void)take_peer_cid(p);
  return true;
}

bool connection::take_peer_cid(std::size_t p) noexcept {
  for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
    if (peer_cids_[i].live && !peer_cids_[i].used) {
      paths_[p].peer_cid = i;
      peer_cids_[i].used = true;
      name_token(peer_cids_[i]);
      return true;
    }
  }
  return false;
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
  name_token(c);
  if (c.seq >= peer_retire_prior_to_)
    peer_retired_.add_merge(c.seq, c.seq + 1);
  return true;
}

void connection::retire_unused_ids() noexcept {
  for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
    if (!peer_cids_[i].live || !peer_cids_[i].used)
      continue;
    bool in_use = false;
    for (const auto& pa : paths_)
      in_use |= pa.live && pa.peer_cid == i;
    if (!in_use)
      (void)retire_peer_cid(i); // else tried again the next time
  }
}

std::size_t connection::choose_path_cid(std::size_t p, std::span<const std::byte> dcid) noexcept {
  // 9.5: never one ID to two peer addresses, except that a peer whose packets keep their
  // DCID did not move on purpose (a NAT rebinding): it MAY keep the current one.
  if (paths_[active_].dcid == dcid) {
    ++stats_.cid_reused;
    return peer_cids_.size();
  }
  // 5.1.1: an empty ID is the only one its peer can have, and goes on every path.
  if (peer_initial_scid_.empty())
    return peer_cids_.size();
  return take_peer_cid(p) ? paths_[p].peer_cid : peer_cids_.size() + 1;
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
    if (c.named)
      seat_.owner->remove_name(seat_, name_kind::id, c.cid.bytes());
    c.named = false;
    (void)issue_cid();
    return true;
  }
  return true; // already retired
}

} // namespace vtr::quic
