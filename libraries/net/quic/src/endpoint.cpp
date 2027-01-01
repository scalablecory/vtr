// The server endpoint: routing, Version Negotiation, Retry and stateless resets.
#include <algorithm>
#include <optional>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

namespace {

constexpr std::size_t mac_size = 16;

void address_bytes(crypto::hmac<crypto::sha256>& m, const path_address& a) noexcept {
  const std::byte meta[3] = {static_cast<std::byte>(a.host_len),
                             static_cast<std::byte>(a.port >> 8), static_cast<std::byte>(a.port)};
  m.update(meta);
  m.update(std::span(a.host.data(), a.host_len));
}

// The index's key: nothing that a client sees depends on it but time.
random::key index_secret(std::span<const std::byte, 32> static_key) noexcept {
  crypto::hmac<crypto::sha256> m(static_key);
  constexpr char label[] = "vtr quic index";
  m.update(std::span(reinterpret_cast<const std::byte*>(label), sizeof label - 1));
  auto d = m.finish();
  const random::key out{crypto::load_be64(d.data()), crypto::load_be64(d.data() + 8)};
  crypto::wipe(d);
  return out;
}

bool has_id(const closed_connection& k, std::span<const std::byte> id) noexcept {
  for (std::size_t i = 0; i < k.cid_count; ++i)
    if (k.cids[i] == id)
      return true;
  return false;
}

} // namespace

endpoint::endpoint(const endpoint_config& cfg, std::span<connection* const> slots,
                   std::span<closed_connection> closed) noexcept
    : cfg_(cfg), slots_(slots), closed_(closed), secret_(index_secret(cfg.connection.static_key)) {
  for (closed_connection& k : closed_)
    record_ends_.insert(*::new (static_cast<void*>(&k)) closed_connection);
  for (std::size_t i = slots_.size(); i-- != 0;) // so the first slot is the first free one
    slots_[i]->sit_down(*this, static_cast<std::uint32_t>(i));
}

endpoint::~endpoint() {
  for (place_list& l : places_)
    while (!l.empty())
      l.front().of->stand_up();
}

// ---------------------------------------------------------------------------------------
// What the connections say (detail/seat.hpp)

std::uint32_t endpoint::hash(detail::name_kind kind,
                             std::span<const std::byte> name) const noexcept {
  random::key k = secret_;
  if (kind == detail::name_kind::reset_token)
    k.k1 = ~k.k1; // so no ID is found as a token
  return static_cast<std::uint32_t>(random::siphash13(k, name) >> 32);
}

detail::seat_owner::answer endpoint::add_name(detail::seat& of, detail::name_kind kind,
                                              std::span<const std::byte> name) noexcept {
  // A record whose period is over still counts here: another draw costs less than a clock.
  if (kind == detail::name_kind::id && whose(name, instant::min()) != 0)
    return answer::taken;
  const std::uint32_t hashed = hash(kind, name);
  // A token is what the client says it is: with one for all its connections it would make a run
  // of equal entries, which each datagram of others nearby would have to pass.
  if (kind == detail::name_kind::reset_token) {
    unsigned same = 0;
    if (index_.find(hashed, [&](std::uint32_t) { return ++same == max_same_token; }) != 0)
      return answer::taken;
  }
  if (kind == detail::name_kind::first_id)
    forget_records_of(hashed, name);
  return index_.insert(hashed, slot_number(of.number)) ? answer::added : answer::no_memory;
}

void endpoint::remove_name(detail::seat& of, detail::name_kind kind,
                           std::span<const std::byte> name) noexcept {
  index_.erase(hash(kind, name), slot_number(of.number));
}

void endpoint::forget_records_of(std::uint32_t hashed, std::span<const std::byte> id) noexcept {
  while (const std::uint32_t number = index_.find(hashed, [&](std::uint32_t n) {
    return (n & record_bit) != 0 && has_id(closed_[n & ~record_bit], id);
  })) {
    index_.erase(hashed, number);
    closed_connection& k = closed_[number & ~record_bit];
    std::size_t at = 0;
    while (!(k.cids[at] == id))
      ++at;
    k.cids[at] = k.cids[--k.cid_count];
  }
}

endpoint::place endpoint::place_for(const connection& c, place now) noexcept {
  switch (c.state()) {
  case conn_state::idle:
  case conn_state::closed:
    return place::free;
  case conn_state::handshaking:
    return c.address_validated() ? place::open : place::unvalidated;
  case conn_state::established:
    return place::open;
  case conn_state::closing:
  case conn_state::draining:
    // One that was open is proven, also when its client had just moved to a new address; a proof
    // brings the connection there at once.
    return now == place::unvalidated ? now : place::closing;
  }
  return place::open;
}

bool endpoint::is_live(const connection& c) noexcept {
  return c.state() == conn_state::handshaking || c.state() == conn_state::established;
}

void endpoint::set_live(detail::seat& of, bool live) noexcept {
  if (live != of.live)
    live ? ++live_ : --live_;
  of.live = live;
}

void endpoint::state_changed(detail::seat& of) noexcept {
  set_live(of, is_live(*of.of));
  const place to = place_for(*of.of, of.in);
  const bool over = to == place::unvalidated && of.of->state() != conn_state::handshaking;
  if (to == of.in && !over)
    return;
  if (of.in != place::none) {
    place_list::erase(of);
    --count(of.in);
  }
  of.in = to;
  ++count(to);
  if (to == place::free) {
    end_session(of);
    no_turn(of);
    list(to).push_front(of);
  } else if (over) {
    list(to).push_front(of); // nothing is owed to it: it gives way before any handshake
  } else {
    list(to).push_back(of);
  }
}

void endpoint::end_session(detail::seat& of) noexcept {
  if (!of.session)
    return;
  of.session = false;
  of.of->tls_ = nullptr;
  cfg_.tls.done(cfg_.tls.ctx, of.number);
}

void endpoint::leave(detail::seat& of) noexcept {
  end_session(of);
  set_live(of, false);
  no_turn(of);
  place_list::erase(of);
  --count(of.in);
  of.in = place::none;
}

void endpoint::no_turn(detail::seat& of) noexcept {
  if (of.detail::ready_hook::linked())
    ready_list::erase(of);
  if (of.armed())
    timers_.erase(of);
}

// ---------------------------------------------------------------------------------------
// Turns

void endpoint::ready(connection& c) noexcept {
  detail::seat& s = c.seat_;
  if (may_turn(s) && !s.detail::ready_hook::linked())
    ready_.push_back(s);
}

void endpoint::ready_first(connection& c) noexcept {
  detail::seat& s = c.seat_;
  if (!may_turn(s))
    return;
  if (s.detail::ready_hook::linked())
    ready_list::erase(s);
  ready_.push_front(s);
  first_ = true;
}

void endpoint::after_round(connection& c) noexcept {
  detail::seat& s = c.seat_;
  if (!may_turn(s))
    return;
  if (s.detail::ready_hook::linked())
    ready_list::erase(s);
  after_round_.push_back(s);
}

void endpoint::ready_all() noexcept {
  for (place_list& l : places_)
    l.for_each([this](detail::seat& s) { ready(*s.of); });
}

connection* endpoint::next_turn(instant now, bool due_only) noexcept {
  if (!due_only && !ready_.empty() && (first_ || !due_next_ || now < timers_.next())) {
    if (!first_)
      due_next_ = true;
    first_ = false;
    return ready_.pop_front()->of;
  }
  due_next_ = false;
  detail::seat* const due = timers_.pop_expired(now);
  if (due == nullptr)
    return nullptr;
  if (due->detail::ready_hook::linked())
    ready_list::erase(*due);
  return due->of;
}

void endpoint::settle(connection& c) noexcept {
  detail::seat& s = c.seat_;
  if (!may_turn(s))
    return;
  const instant at = c.next_timeout();
  if (s.armed()) {
    if (s.when == at)
      return;
    timers_.erase(s);
  }
  s.when = at;
  if (at != instant::max())
    timers_.insert(s);
}

// ---------------------------------------------------------------------------------------
// Datagrams

void endpoint::limit_receive(std::size_t octets) noexcept {
  config& c = cfg_.connection;
  constexpr std::size_t largest = 65527; // RFC 9000 18.2's maximum
  const std::size_t configured = c.max_udp_payload_size != 0 ? c.max_udp_payload_size : largest;
  std::size_t limit = octets < configured ? octets : configured;
  if (limit < c.max_datagram_size)
    limit = c.max_datagram_size;
  c.max_udp_payload_size = limit;
}

std::uint32_t endpoint::whose(std::span<const std::byte> id, instant now) const noexcept {
  return index_.find(hash(detail::name_kind::id, id), [&](std::uint32_t number) {
    if ((number & record_bit) == 0)
      return slots_[number - 1]->owns_cid(id);
    const closed_connection& k = closed_[number & ~record_bit];
    return now < k.until && has_id(k, id);
  });
}

connection* endpoint::reset_by(std::span<const std::byte> datagram,
                               const path_address& from) const noexcept {
  if (datagram.size() < min_stateless_reset)
    return nullptr;
  const std::uint32_t number = index_.find(
      hash(detail::name_kind::reset_token, datagram.last(reset_token_size)), [&](std::uint32_t n) {
        if ((n & record_bit) != 0)
          return false;
        const connection& c = *slots_[n - 1];
        return (c.state() == conn_state::established || c.state() == conn_state::handshaking) &&
               c.peer_address() == from && c.check_reset_token(datagram);
      });
  return number == 0 ? nullptr : slots_[number - 1];
}

std::size_t endpoint::answer_closed(closed_connection& k, std::size_t size,
                                    const path_address& from, std::span<std::byte> reply) noexcept {
  // 10.2.1: from an address the connection never validated, discarded.
  if (k.size == 0 || !(from == k.peer))
    return 0;
  k.received += size;
  // Like the connection's own closing state: an answer at the 1st, 2nd, 4th, ... datagram.
  if (++k.arrived < k.answered)
    return 0;
  k.answered = k.arrived * 2;
  // 10.2.1: without the keys, never more than three times what arrived.
  if (k.sent + k.size > 3 * k.received || reply.size() < k.size)
    return 0;
  std::copy_n(k.datagram.begin(), k.size, reply.begin());
  k.sent += k.size;
  ++stats_.closed_replies;
  return k.size;
}

connection* endpoint::retire_closing(instant now) noexcept {
  closed_connection* const record = record_ends_.first();
  if (record == nullptr || now < record->when || list(place::closing).empty())
    return nullptr;
  connection& c = *list(place::closing).front().of;
  closed_connection& k = *record;
  const std::uint32_t number = record_number(static_cast<std::size_t>(record - closed_.data()));
  for (std::size_t i = 0; i < k.cid_count; ++i)
    index_.erase(hash(detail::name_kind::id, k.cids[i].bytes()), number);
  k.cid_count = static_cast<std::uint8_t>(c.routing_cids(k.cids));
  k.peer = c.peer_address();
  k.size = static_cast<std::uint16_t>(c.closing_datagram(k.datagram, now));
  k.until = c.next_timeout(); // after the send, which starts a closing period not yet begun
  k.arrived = k.answered = 0;
  k.received = k.sent = 0;
  record_ends_.move(k, k.until);
  c.reset();
  // As many as were just taken out. One that finds no memory all the same is forgotten: its
  // peer gets a stateless reset.
  std::size_t kept = 0;
  for (std::size_t i = 0; i < k.cid_count; ++i)
    if (index_.insert(hash(detail::name_kind::id, k.cids[i].bytes()), number))
      k.cids[kept++] = k.cids[i];
  k.cid_count = static_cast<std::uint8_t>(kept);
  ++stats_.retired;
  return &c;
}

gave_way endpoint::slot_for(bool address_validated, instant now,
                            std::span<std::byte> farewell) noexcept {
  if (count(place::free) != 0)
    return {.conn = list(place::free).front().of};
  // Next, the slot of a connection that has closed: one that nobody proved, then one whose
  // record answers for it. Only then a live handshake.
  if (const gave_way it = end_unproven(instant::min(), now, farewell); it.conn != nullptr)
    return it;
  if (connection* const c = retire_closing(now))
    return {.conn = c};
  return address_validated ? end_unproven(now - unproven_for, now, farewell) : gave_way{};
}

void endpoint::refuse(connection& conn) noexcept { conn.fail(transport_error::connection_refused); }

bool endpoint::gives_way(const connection& c, instant latest) const noexcept {
  if (c.state() != conn_state::handshaking)
    return true;
  // Without a limit nothing says when it began, and nothing else would end it.
  const instant end = c.handshake_deadline_;
  return latest != instant::min() &&
         (end == instant::max() || end - cfg_.connection.handshake_timeout <= latest);
}

gave_way endpoint::end_unproven(instant latest, instant now,
                                std::span<std::byte> farewell) noexcept {
  if (list(place::unvalidated).empty())
    return {};
  connection& c = *list(place::unvalidated).front().of;
  gave_way out{.conn = &c, .to = c.peer_address()};
  if (!gives_way(c, latest))
    return {};
  if (c.state() == conn_state::handshaking) {
    c.fail(transport_error::connection_refused, 0);
    out.size = c.closing_datagram(farewell, now);
  }
  ++stats_.evicted;
  c.reset();
  return out;
}

gave_way endpoint::end_for_memory(instant now, std::span<std::byte> farewell) noexcept {
  gave_way last;
  for (bool live = false; !live && !list(place::unvalidated).empty();) {
    live = list(place::unvalidated).front().of->state() == conn_state::handshaking;
    const gave_way next = end_unproven(now - unproven_for, now, farewell);
    if (next.conn == nullptr)
      break;
    last = next;
  }
  return last;
}

std::size_t endpoint::make_token(const path_address& client, std::span<const std::byte> odcid,
                                 std::span<const std::byte> scid, instant now,
                                 std::span<std::byte> out) const noexcept {
  // time (8) | odcid length (1) | odcid | HMAC(key, "retry" | time | address | odcid | scid)
  const std::size_t n = 8 + 1 + odcid.size() + mac_size;
  if (odcid.size() > max_cid_length || out.size() < n)
    return 0;
  const auto t = static_cast<std::uint64_t>(now.ns);
  for (std::size_t i = 0; i < 8; ++i)
    out[i] = static_cast<std::byte>(t >> (56 - 8 * i));
  out[8] = static_cast<std::byte>(odcid.size());
  std::copy(odcid.begin(), odcid.end(), out.begin() + 9);
  crypto::hmac<crypto::sha256> m(cfg_.connection.static_key);
  constexpr char label[] = "vtr quic retry";
  m.update(std::span(reinterpret_cast<const std::byte*>(label), sizeof label - 1));
  m.update(out.first(9 + odcid.size()));
  address_bytes(m, client);
  m.update(scid);
  const auto d = m.finish();
  std::copy_n(d.begin(), mac_size, out.begin() + static_cast<std::ptrdiff_t>(9 + odcid.size()));
  return n;
}

bool endpoint::check_token(std::span<const std::byte> token, const path_address& client,
                           std::span<const std::byte> scid, instant now,
                           connection_id& odcid) const noexcept {
  if (token.size() < 9 + mac_size)
    return false;
  const std::size_t olen = static_cast<std::uint8_t>(token[8]);
  if (olen > max_cid_length || token.size() != 9 + olen + mac_size)
    return false;
  std::array<std::byte, 9 + max_cid_length + mac_size> expect{};
  if (make_token(client, token.subspan(9, olen), scid,
                 instant{static_cast<std::int64_t>(crypto::load_be64(token.data()))},
                 expect) != token.size())
    return false;
  if (!crypto::equal(std::span(expect.data(), token.size()), token))
    return false;
  const instant issued{static_cast<std::int64_t>(crypto::load_be64(token.data()))};
  if (issued > now || now - issued > cfg_.token_lifetime)
    return false;
  odcid = connection_id(token.subspan(9, olen));
  return true;
}

std::size_t endpoint::stateless_reset(std::span<const std::byte> d, std::span<const std::byte> dcid,
                                      instant now, std::span<std::byte> reply) noexcept {
  // 10.3.3: smaller than what caused it, and at least 21 bytes; rate limited.
  if (d.size() <= min_stateless_reset || reply.size() < min_stateless_reset) {
    ++stats_.resets_limited;
    return 0;
  }
  if (now - window_start_ >= cfg_.reset_window || now < window_start_) {
    window_start_ = now;
    window_resets_ = 0;
  }
  if (window_resets_ >= cfg_.resets_per_window) {
    ++stats_.resets_limited;
    return 0;
  }
  const std::size_t size = std::min({d.size() - 1, std::size_t{43}, reply.size()});
  std::array<std::byte, 64> random{};
  if (!cfg_.connection.entropy.fill(std::span(random.data(), size - reset_token_size)))
    return 0;
  std::array<std::byte, reset_token_size> token{};
  stateless_reset_token(cfg_.connection.static_key, dcid, token);
  const std::size_t n = write_stateless_reset(reply, size, token, random);
  if (n) {
    ++window_resets_;
    ++stats_.stateless_resets;
  }
  return n;
}

endpoint::outcome endpoint::receive(std::span<std::byte> d, const path_address& from, instant now,
                                    std::span<std::byte> reply) noexcept {
  outcome out;
  ++stats_.datagrams;
  header h;
  const auto st = parse_header(d, cfg_.connection.local_cid_length, h);
  if (st == header_status::malformed) {
    ++stats_.dropped;
    return out;
  }
  // Version Negotiation for a version we do not speak (6.1), only for datagrams a client's
  // Initial could be (at least 1200 bytes), so it cannot be used to amplify.
  if (h.type == packet_type::unknown_version) {
    if (d.size() < min_initial_datagram || reply.size() < min_initial_datagram) {
      ++stats_.dropped;
      return out;
    }
    std::byte r = std::byte{0};
    (void)cfg_.connection.entropy.fill(std::span(&r, 1));
    // Version 1 and a reserved version (0x?a?a?a?a, 6.3) so clients do not ossify.
    const std::uint32_t versions[] = {version_1, 0x1a2a3a4a};
    out.reply =
        write_version_negotiation(reply, h.dcid, h.scid, versions, static_cast<std::uint8_t>(r));
    if (out.reply)
      ++stats_.version_negotiations;
    return out;
  }
  if (h.type == packet_type::version_negotiation) {
    ++stats_.dropped;
    return out;
  }
  if (const std::uint32_t number = whose(h.dcid, now); (number & record_bit) != 0) {
    out.reply = answer_closed(closed_[number & ~record_bit], d.size(), from, reply);
    return out;
  } else if (number != 0) {
    out.conn = slots_[number - 1];
    out.conn->receive(d, from, 0, now);
    if (out.conn->session_over())
      end_session(out.conn->seat_);
    ++stats_.routed;
    return out;
  }
  if (h.type == packet_type::one_rtt) {
    // 10.3.1: a datagram no connection ID routes may be the stateless reset of a client
    // that lost its state.
    out.conn = reset_by(d, from);
    if (out.conn != nullptr)
      out.conn->receive(d, from, 0, now);
    else
      out.reply = stateless_reset(d, h.dcid, now, reply);
    return out;
  }
  if (h.type != packet_type::initial || st != header_status::ok) {
    ++stats_.dropped;
    return out;
  }
  if (d.size() < min_initial_datagram) {
    ++stats_.short_initials; // 14.1
    return out;
  }
  // 7.2: a client's first DCID has at least 8 unpredictable bytes (a Retry's SCID, which
  // a token answers, may be shorter).
  if (h.token.empty() && h.dcid.size() < min_initial_dcid) {
    ++stats_.short_initials;
    return out;
  }
  return start(d, h, from, now, reply);
}

std::size_t endpoint::retry(const header& h, const path_address& from, instant now,
                            std::span<std::byte> reply) noexcept {
  if (reply.size() < min_initial_datagram)
    return 0;
  connection_id scid;
  scid.resize(cfg_.connection.local_cid_length);
  std::array<std::byte, 9 + max_cid_length + mac_size> token{};
  std::byte r = std::byte{0};
  if (!cfg_.connection.entropy.fill(scid.data()) || !cfg_.connection.entropy.fill(std::span(&r, 1)))
    return 0;
  const std::size_t tl = make_token(from, h.dcid, scid.bytes(), now, token);
  const std::size_t size = write_retry(reply, h.scid, scid.bytes(), h.dcid,
                                       std::span(token.data(), tl), static_cast<std::uint8_t>(r));
  stats_.retries += size != 0;
  return size;
}

endpoint::begun endpoint::begin(connection& c, const accept_info& info, const path_address& from,
                                instant now) noexcept {
  if (c.state() != conn_state::idle)
    c.reset();
  tls_session* const tls = cfg_.tls.make(cfg_.tls.ctx, c.seat_.number);
  c.seat_.session = tls != nullptr && cfg_.tls.done != nullptr;
  const std::uint64_t before = c.statistics().no_memory;
  if (tls != nullptr && c.accept(cfg_.connection, *tls, info, from, now))
    return begun::yes;
  const bool memory = tls == nullptr || c.statistics().no_memory != before;
  c.reset();
  return memory ? begun::no_memory : begun::no;
}

endpoint::outcome endpoint::start(std::span<std::byte> d, const header& h, const path_address& from,
                                  instant now, std::span<std::byte> reply) noexcept {
  outcome out;
  if (!takes_clients_) [[unlikely]] {
    ++stats_.refused;
    out.reply = refusal(h, reply);
    return out;
  }
  accept_info info;
  info.dcid = h.dcid;
  info.scid = h.scid;
  info.odcid = h.dcid;
  connection_id odcid;
  // Address validation first when asked to, and when the slots run short, so a spoofed
  // Initial cannot take one (8.1.2).
  if (h.token.empty() && (cfg_.require_retry || count(place::free) <= cfg_.retry_reserve)) {
    out.reply = retry(h, from, now, reply);
    return out;
  }
  if (!h.token.empty()) {
    if (!check_token(h.token, from, h.dcid, now, odcid)) {
      ++stats_.invalid_tokens; // 8.1.3: dropped
      return out;
    }
    info.odcid = odcid.bytes();
    info.retried = true;
    info.address_validated = true;
  }
  gave_way slot = slot_for(info.address_validated, now, reply);
  begun did = slot.conn != nullptr ? begin(*slot.conn, info, from, now) : begun::no;
  bool may_wait = slot.conn == nullptr; // for the unproven ones, which can give way later
  if (did == begun::no_memory) {
    // There is a slot and no memory for a handshake (connection_pools, the TLS sessions'), or no
    // room under the tls_factory's limit: the same rule as for slots.
    if (!info.address_validated) {
      out.reply = retry(h, from, now, reply);
      return out;
    }
    const std::optional<gave_way> last = cfg_.tls.make_room != nullptr
                                             ? cfg_.tls.make_room(cfg_.tls.ctx, *this, now, reply)
                                             : end_for_memory(now, reply);
    may_wait = last.has_value();
    if (may_wait && last->conn != nullptr) {
      slot = *last;
      did = begin(*slot.conn, info, from, now);
    }
  }
  out.reply = slot.size;
  if (slot.size != 0)
    out.evicted = slot.to;
  if (did == begun::yes) {
    slot.conn->receive(d, from, 0, now);
    ++stats_.accepted;
    out.conn = slot.conn;
    out.accepted = true;
    return out;
  }
  if (info.address_validated &&
      (slot.size != 0 || (may_wait && !list(place::unvalidated).empty()))) {
    // No answer: the client sends its Initial again (unproven_for). Who gave way hears of it.
    ++stats_.put_off;
    return out;
  }
  ++stats_.refused;
  out.reply = refusal(h, reply);
  return out;
}

std::size_t endpoint::refusal(const header& h, std::span<std::byte> reply) const noexcept {
  // 5.2.2: one Initial packet with CONNECTION_CLOSE (CONNECTION_REFUSED), under the
  // Initial keys of the client's DCID, so nothing is kept. Some 70 bytes answer an Initial
  // of at least 1200: well within three times what arrived (8.1). Not ack-eliciting, so
  // not padded (14.1).
  packet_key read, write;
  initial_keys(h.dcid, role::server, read, write, cfg_.connection.cpu);
  constexpr std::size_t pn_len = 1; // packet number 0; the frame leaves room for the sample
  writer w(reply);
  w.u8(static_cast<std::uint8_t>(0xc0 | (pn_len - 1))); // Initial (17.2.2)
  w.uint(version_1, 4);
  w.u8(static_cast<std::uint8_t>(h.scid.size()));
  w.bytes(h.scid);
  w.u8(static_cast<std::uint8_t>(h.dcid.size()));
  w.bytes(h.dcid);
  w.varint(0); // no token
  std::byte* length_at = w.reserve(2);
  const std::size_t pn_at = w.size();
  w.uint(0, pn_len);
  const std::size_t hdr = w.size();
  write_connection_close(w, false, static_cast<std::uint64_t>(transport_error::connection_refused),
                         0, {});
  const std::size_t body = w.size() - hdr;
  w.zeros(aead_tag_size);
  if (!w.ok() || length_at == nullptr)
    return 0;
  put_varint_at(length_at, pn_len + body + aead_tag_size, 2);
  const std::size_t total = hdr + body + aead_tag_size;
  if (!write.seal(0, reply.first(hdr), reply.subspan(hdr, body), reply.subspan(hdr, total - hdr)) ||
      !protect_header(write, reply.first(total), pn_at, pn_len))
    return 0;
  return total;
}

} // namespace vtr::quic
