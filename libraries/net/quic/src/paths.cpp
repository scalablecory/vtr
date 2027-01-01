// The QUIC connection's network paths (RFC 9000 8.2 and 9): finding and adding one, its
// validation, a server that follows its client to another address, and a client that moves.
// When a validation runs out is in closing.cpp, the connection's IDs in connection_ids.cpp.
#include <algorithm>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/larger_datagrams.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t lvl(level which) noexcept { return static_cast<std::size_t>(which); }
} // namespace

std::size_t connection::find_path(const path_address& a, std::uint8_t local) const noexcept {
  for (std::size_t i = 0; i < paths_.size(); ++i)
    if (paths_[i].live && paths_[i].addr == a && paths_[i].local == local)
      return i;
  return paths_.size();
}

std::size_t connection::spare_path() const noexcept {
  std::size_t spare = paths_.size();
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    const auto& pa = paths_[i];
    if (i == active_)
      continue;
    if (!pa.live)
      return i;
    if (spare == paths_.size() ||
        (pa.verified == paths_[spare].verified ? pa.inactive_since < paths_[spare].inactive_since
                                               : paths_[spare].verified))
      spare = i;
  }
  return spare;
}

void connection::add_path(std::size_t p, const path_address& a, std::uint8_t local) noexcept {
  paths_[p] = path{};
  paths_[p].live = true;
  paths_[p].addr = a;
  paths_[p].local = local;
  paths_[p].inactive_since = now_;
  paths_[p].peer_cid = paths_[active_].peer_cid;
}

void connection::heard_from(std::size_t p, std::size_t bytes) noexcept {
  if (p == paths_.size()) { // refused, since every ID is in use: a later packet finds one
    if (paths_[active_].verified)
      spare_an_id(true);
    return;
  }
  auto& pa = paths_[p];
  pa.received += bytes;
  if (pa.challenge_outstanding) {
    const instant sent = pa.challenge_next - pa.challenge_wait;
    pa.challenge_wait =
        std::min(pa.challenge_wait, std::max(pto(), (now_ - pa.challenge_began) / 4));
    pa.challenge_next = sent + pa.challenge_wait;
  }
}

void connection::start_validation(std::size_t p, instant now) noexcept {
  paths_[p].verified = false;
  challenge(p, now);
}

bool connection::owe_challenge(path& pa) noexcept {
  std::array<std::byte, 8> data{};
  if (!cfg_.entropy.fill(data)) {
    ++stats_.path_failures;
    return false;
  }
  pa.challenges[pa.challenged++ % pa.challenges.size()] = data;
  pa.challenge_pending = true;
  return true;
}

void connection::challenge(std::size_t p, instant now) noexcept {
  auto& pa = paths_[p];
  if (pa.challenge_outstanding)
    return; // it ends when it would have
  pa.challenged = 0;
  pa.challenge_began = now;
  if (!owe_challenge(pa))
    return;
  pa.challenge_outstanding = true;
  // 8.2.4: three times the larger of the PTO and the PTO with the initial RTT.
  const duration fresh = initial_rtt + std::max(initial_rtt * 2, granularity);
  pa.challenge_deadline = now + std::max(pto(), fresh) * 3;
  pa.challenge_wait = pto();
  pa.challenge_next = now + pa.challenge_wait;
}

void connection::challenge_again(path& pa, instant now) noexcept {
  if (pa.challenge_pending)
    return;
  const instant sent = pa.challenge_next - pa.challenge_wait;
  if (now - sent < (now - pa.challenge_began) / 4) {
    --pa.challenged; // in the last one's place, so that older ones can still be answered
    (void)owe_challenge(pa);
  } else if (owe_challenge(pa)) {
    pa.challenge_next = now + pa.challenge_wait;
  }
}

void connection::on_path_response(const frame& f, instant now) noexcept {
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    auto& pa = paths_[i];
    if (!pa.live || !pa.challenge_outstanding)
      continue;
    bool ours = false; // a loop, since std::find takes far more of an image
    for (std::size_t k = 0; k < std::min<std::size_t>(pa.challenged, pa.challenges.size()); ++k)
      ours |= __builtin_memcmp(pa.challenges[k].data(), f.path_data.data(), 8) == 0;
    if (!ours)
      continue;
    pa.challenge_outstanding = false;
    pa.challenge_pending = false;
    pa.verified = true;
    pa.validated = true;
    pa.challenge_deadline = instant::max();
    ++stats_.paths_validated;
    if (migrating_ && i != active_) {
      // The client's new path works: move to it (9.2) and retire the old ID.
      const std::size_t old = active_;
      active_ = i;
      migrating_ = false;
      ++stats_.migrations;
      migrated_event_ = true;
      paths_[old].live = false;
      retire_unused_ids();
      measure_anew();
    }
    if (i == active_) {
      kept_.live = false; // the peer owns this address (9.4)
      if (role_ == role::server)
        spare_an_id(false);
    }
    (void)now;
  }
}

void connection::spare_an_id(bool needed) noexcept {
  if (retire_count_ != 0)
    return;
  std::size_t unused = 0, others = 0, first = paths_.size();
  for (const auto& c : peer_cids_)
    unused += c.live && !c.used;
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    if (i == active_ || !paths_[i].live || paths_[i].peer_cid == paths_[active_].peer_cid ||
        (paths_[i].probed && !needed))
      continue;
    ++others;
    if (first == paths_.size() || paths_[i].inactive_since < paths_[first].inactive_since)
      first = i;
  }
  if (unused >= others)
    return;
  paths_[first].live = false;
  retire_unused_ids();
}

void connection::measure_anew() noexcept {
  if (mem_.larger != nullptr)
    mem_.larger->calls_.new_host(*this);
  cc_.reset(cfg_.max_datagram_size);
  rtt_.reset();
  epoch_ = ++last_epoch_;
  epoch_from_ = spaces_[lvl(level::application)].next_pn;
}

void connection::measures_follow(std::size_t old, std::size_t p) noexcept {
  const auto& from = paths_[old];
  const auto& to = paths_[p];
  if (from.addr.same_host(to.addr))
    return;
  if (kept_.live && kept_.addr.same_host(to.addr)) {
    cc_ = kept_.cc;
    rtt_ = kept_.rtt;
    epoch_ = kept_.epoch;
    epoch_from_ = spaces_[lvl(level::application)].next_pn; // some before went elsewhere
    kept_.live = false;
    if (mem_.larger != nullptr)
      mem_.larger->calls_.new_host(*this);
    return;
  }
  // kept_ is of the proven host already when the way here led over another unproven one.
  if (to.verified)
    kept_.live = false;
  else if (!kept_.live)
    kept_ = {.live = true, .epoch = epoch_, .addr = from.addr, .rtt = rtt_, .cc = cc_};
  measure_anew();
}

new_reno* connection::window_of(const detail::sent_packet& packet) noexcept {
  if (packet.epoch == epoch_)
    return &cc_;
  return kept_.live && packet.epoch == kept_.epoch ? &kept_.cc : nullptr;
}

void connection::maybe_migrate(std::size_t p, std::uint64_t pn, instant now) noexcept {
  if (has_nonprobing_ && pn < largest_nonprobing_)
    return; // only the highest-numbered non-probing packet moves us (9.3)
  has_nonprobing_ = true;
  largest_nonprobing_ = pn;
  if (p == active_ || p == paths_.size() || role_ == role::client)
    return;
  if (paths_[p].peer_cid == peer_cids_.size() && !take_peer_cid(p)) {
    ++stats_.migration_refused; // no ID to send there with (9.5)
    return;
  }
  const std::size_t old = active_;
  active_ = p;
  paths_[p].probed = false;
  paths_[old].inactive_since = now;
  ++stats_.migrations;
  migrated_event_ = true;
  // 9.3.3: the previous path is challenged, still the fallback while it answers. A copy
  // that an off-path attacker forwards looks like a rebinding, also from an address that
  // was validated; the peer's answer on the previous path (a non-probing packet) moves the
  // connection back. One that was not validated yet is still being challenged.
  if (paths_[old].doubtful)
    paths_[old].live = false;
  else if (paths_[old].verified)
    challenge(old, now); // by the RTT there, so before the reset
  measures_follow(old, p);
  // The path's connection ID was chosen when it appeared (choose_path_cid, 9.5). Back on a
  // path that was validated there is no second validation (9.3 permits it), but one that goes
  // on since the path was left is not over: else copies from there would renew it for ever.
  if (!paths_[p].verified && paths_[p].challenge_outstanding)
    challenge_again(paths_[p], now);
  else if (!paths_[p].verified)
    start_validation(p, now);
  if (paths_[old].doubtful)
    retire_unused_ids();
}

bool connection::migrate(std::uint8_t local) noexcept {
  if (role_ != role::client || !confirmed_ || peer_tp_.disable_active_migration || migrating_ ||
      state_ != conn_state::established)
    return false;
  const std::size_t p = spare_path();
  if (!take_peer_cid(p))
    return false; // 9.5: a new local address needs a new connection ID
  const std::size_t fresh = paths_[p].peer_cid;
  add_path(p, paths_[active_].addr, local);
  paths_[p].peer_cid = fresh;
  retire_unused_ids();        // the ID of a path whose place it took
  paths_[p].validated = true; // the server's address is not in question
  migrating_ = true;
  start_validation(p, now_);
  return true;
}

} // namespace vtr::quic
