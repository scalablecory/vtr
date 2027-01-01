// The bodies of resolver.hpp's parse_response and of resolver's and named_endpoint's
// member functions (vtr/dns/resolver.hpp, which declares them with their contracts). Part
// of resolver.hpp, which includes it at its end; included first, it includes
// resolver.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep

namespace vtr::dns {

inline std::optional<response> parse_response(std::span<const std::byte> msg, std::uint16_t id,
                                              const name& q, std::uint16_t type) noexcept {
  reader r(msg);
  const auto h = r.read_header();
  if (!h || !h->is_response() || h->id != id || h->opcode() != 0 || h->qdcount != 1)
    return std::nullopt;
  reader::question qq;
  if (!r.read_question(qq) || !equal(qq.qname, q) || qq.type != type || qq.qclass != class_in)
    return std::nullopt;
  response out;
  out.code = static_cast<rcode>(h->flags & 0xf);
  out.truncated = (h->flags & flag_tc) != 0;
  out.recursion_available = (h->flags & flag_ra) != 0;
  if (out.truncated)
    return out; // the rest may be cut short; the caller does not use it
  const std::size_t want = detail::address_size(type);
  name target = q;
  std::uint32_t ttl = 0xffffffffu;
  const auto clamp = [](std::uint32_t t) { return t & 0x80000000u ? 0u : t; };
  // Answers: follow the CNAME chain from the question's name (RFC 1034 3.6.2), records
  // in any order; at most max_cname_chain links.
  const std::size_t answers_at = r.offset();
  for (unsigned hop = 0; hop <= max_cname_chain; ++hop) {
    reader a(msg);
    a.seek(answers_at);
    bool moved = false;
    for (unsigned i = 0; i < h->ancount; ++i) {
      reader::record rec;
      if (!a.read_record(rec))
        return std::nullopt;
      if (rec.rclass != class_in || !equal(rec.rname, target))
        continue;
      if (rec.type == type_cname && !moved) {
        name next;
        if (!detail::rdata_name(msg, rec.rdata, next))
          return std::nullopt;
        ttl = std::min(ttl, clamp(rec.ttl));
        target = next;
        moved = true;
      }
    }
    if (!moved)
      break;
    if (hop == max_cname_chain) { // a longer chain, or a loop: this name's failure
      out.code = rcode::server_failure;
      return out;
    }
  }
  reader a(msg);
  a.seek(answers_at);
  for (unsigned i = 0; i < h->ancount; ++i) {
    reader::record rec;
    if (!a.read_record(rec))
      return std::nullopt;
    if (rec.type != type || rec.rclass != class_in || !equal(rec.rname, target) ||
        rec.rdata.size() != want)
      continue;
    ttl = std::min(ttl, clamp(rec.ttl));
    if (out.count < max_addresses)
      std::memcpy(out.addresses[out.count++].data(), rec.rdata.data(), want);
    else
      ++out.dropped;
  }
  out.ttl = out.count ? ttl : 0;
  // A negative answer's TTL: the SOA's in the authority section, at most its MINIMUM. NS
  // records there without an SOA make it a referral (RFC 2308 2.2).
  if (out.count == 0 && (out.code == rcode::name_error || out.code == rcode::no_error)) {
    bool ns = false;
    for (unsigned i = 0; i < h->nscount; ++i) {
      reader::record rec;
      if (!a.read_record(rec))
        return std::nullopt;
      ns |= rec.type == type_ns;
      if (rec.type != type_soa || rec.rdata.size() < 22 || out.negative_ttl)
        continue;
      // MINIMUM is the last field, after two names and four 32-bit values.
      const std::uint32_t minimum = load_be32(rec.rdata.data() + rec.rdata.size() - 4);
      out.negative_ttl = std::min(clamp(rec.ttl), clamp(minimum));
    }
    out.referral = ns && !out.negative_ttl && out.code == rcode::no_error;
  }
  return out;
}

namespace detail {
inline const config& checked(const config& c) {
  if (c.timeout <= time::duration::zero())
    vtr::raise<vtr::invalid_argument>(config_error::timeout);
  if (c.attempts == 0 || c.attempts > config::max_attempts)
    vtr::raise<vtr::invalid_argument>(config_error::attempts);
  if (c.failure_ttl == 0 || c.failure_ttl > c.max_failure_ttl ||
      c.max_failure_ttl > config::longest_failure_ttl)
    vtr::raise<vtr::invalid_argument>(config_error::failure_ttl);
  return c;
}

// Whether `host` is an address and not a name (RFC 1123 2.1: seen before the DNS is asked).
// Then `out`, whose type is set, is its answer: the address, or no_data for the other type.
inline bool given_address(std::string_view host, result& out) noexcept {
  std::uint16_t type = type_a;
  if (const auto v4 = io::parse_ipv4(host)) {
    store_be32(out.addresses[0].data(), v4->value);
  } else if (const auto v6 = io::parse_ipv6(host)) {
    type = type_aaaa;
    std::memcpy(out.addresses[0].data(), v6->bytes.data(), v6->bytes.size());
  } else {
    return false;
  }
  if (out.type == type) {
    out.code = status::ok;
    out.count = 1;
  } else {
    out.code = status::no_data;
    out.addresses[0] = {};
  }
  return true;
}
} // namespace detail

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
void resolver<Sockets, Timers, Slots, Frames, Streams, Order>::set_servers(
    std::span<const endpoint> servers) noexcept {
  const auto had = servers_;
  const std::size_t had_count = std::exchange(server_count_, 0);
  for (const auto& given : servers) {
    const endpoint e = given.port() == 0 ? endpoint{given.address(), server_port} : given;
    // One server named twice would be asked twice as often as RFC 9520 3.1 allows.
    const auto known = std::span(servers_).first(server_count_);
    if (server_count_ < max_servers && std::ranges::find(known, e) == known.end())
      servers_[server_count_++] = e;
  }
  empty_cache();
  if constexpr (has_order) {
    const auto before = std::span(had).first(had_count);
    silent_last::order from;
    from.fill(static_cast<std::uint8_t>(most_servers));
    for (std::size_t i = 0; i < server_count_; ++i)
      if (const auto old = std::ranges::find(before, servers_[i]); old != before.end())
        from[i] = static_cast<std::uint8_t>(old - before.begin());
    order_.moved(from);
  }
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
vtr::task<void> resolver<Sockets, Timers, Slots, Frames, Streams, Order>::listen_in_line(
    socket_type& place, time::instant until, io::linked_cancel_source& wake)
  requires shares_ports
{
  if (place.may_receive()) {
    vtr::lease into = pool_->try_acquire();
    if (!into.empty()) {
      typename Timers::deadline end(*timers_, wake.source(), until);
      if (place.keep(co_await place.receive_from(std::move(into), wake.token())))
        co_return;
    }
    place.rest(); // it cannot read: another one may
    co_await io::pause_until(*timers_, until, wake.token());
  } else {
    const typename socket_type::waiting turn(place, wake.source());
    co_await io::pause_until(*timers_, until, wake.token());
  }
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
bool resolver<Sockets, Timers, Slots, Frames, Streams, Order>::open_for(question& last,
                                                                        endpoint server,
                                                                        const name& q,
                                                                        std::uint16_t type) {
  auto opened = [&] {
    if constexpr (shares_ports)
      return sockets_->open(server);
    else
      return sockets_->open();
  }();
  if (!opened) {
    ++stats_.no_socket;
    return false;
  }
  last.socket.emplace(std::move(*opened));
  last.to = server;
  last.first_sent = timers_->now();
  last.flushes = flushes_;
  if constexpr (shares_ports)
    last.id = last.socket->ask_as(rng_, server, q, type);
  else
    last.id = static_cast<std::uint16_t>(rng_.next32());
  if constexpr (has_edns)
    last.opt.in_first = last.opt.is_new = last.opt.wanted;
  return true;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
template <class W>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask(question& last, endpoint server,
                                                                   const name& q,
                                                                   std::uint16_t type,
                                                                   time::duration wait,
                                                                   io::cancel_token stop, W watch)
    -> vtr::task<attempt> {
  attempt a;
  if constexpr (shares_ports) { // many lookups send through it: not all in one instant
    typename Sockets::turn_to_ask turn(sockets_->line());
    if (last.socket && !(last.to == server))
      last.socket.reset(); // it does not hold a port while it stands in line
    // An answer to the first asking may still come, and then there is nothing to ask again.
    while (!answer_is_here(last) && !turn.may_leave(timers_->now())) {
      if (stop.requested())
        co_return a;
      io::linked_cancel_source src(stop);
      const typename Sockets::turn_to_ask::waiting here(turn, src.source());
      if (last.socket && timers_->now() >= last.socket->closes_by())
        last.socket.reset();
      if (last.socket)
        co_await listen_in_line(*last.socket, std::min(turn.wait_until(), last.socket->closes_by()),
                                src);
      else
        co_await io::pause_until(*timers_, turn.wait_until(), src.token());
    }
    if (last.socket && !answer_is_here(last) && timers_->now() + wait > last.socket->closes_by())
      last.socket.reset(); // the port is to close: a new question, from another one
  }
  if (!last.socket || !(last.to == server)) {
    last.socket.reset(); // before the next is taken: a lookup needs one at a time
    if (!open_for(last, server, q, type)) {
      a.kind = outcome::no_resources;
      co_return a;
    }
  }
  // With its answer here no packet leaves, and no buffer is needed for one.
  vtr::lease l = answer_is_here(last) ? vtr::lease() : pool_->try_acquire();
  if (!answer_is_here(last) && l.empty()) {
    ++stats_.no_buffer;
    a.kind = outcome::no_resources;
    co_return a;
  }
  const std::size_t n = answer_is_here(last) ? 0 : write_question(l.spare(), last, q, type);
  if (!answer_is_here(last) && n == 0) {
    a.kind = outcome::failure;
    co_return a;
  }
  if (!answer_is_here(last))
    l.commit(static_cast<std::uint32_t>(n));
  time::instant sent = timers_->now();
  const time::instant until = sent + wait;
  // A failure to send is a query lost on its way: the wait bounds it, and sends_again() says which
  // is sent again within it.
  for (time::duration pause = time::milliseconds(1);;) {
    auto asked = co_await last.socket->send_to(std::move(l), server, stop);
    a.asked = asked.status.has_value();
    const bool again = !a.asked && sends_again(asked.status.error(), pause);
    if (!again || asked.buffer.empty() || timers_->now() + pause >= until)
      break; // and the buffer goes back: a lookup needs one at a time, and the answer's is next
    l = std::move(asked.buffer);
    if constexpr (shares_ports) { // what comes meanwhile may be another's answer, or this one's
      io::linked_cancel_source src(stop);
      co_await listen_in_line(*last.socket, timers_->now() + pause, src);
    } else {
      co_await io::pause_until(*timers_, timers_->now() + pause, stop);
    }
    if (stop.requested())
      break;
    pause = std::min(pause * 2, longest_pause);
    sent = timers_->now(); // the server is not to blame for the time before
  }
  if (!a.asked) // the lookup has another server to ask meanwhile, or waits
    co_return a;
  if constexpr (watches<W>) // a lookup that follows its waits (decision 0244 amendment A4)
    watch->waiting(lookup_wait<endpoint>{
        .what = lookup_wait<endpoint>::on::answer, .server = server, .until = until});
  // One that another lookup has read counts, also in the moment in which the time ends.
  while (answer_is_here(last) || (!stop.requested() && timers_->now() < until)) {
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(*timers_, src.source(), until);
    if constexpr (shares_ports) { // another lookup may read for this one too
      if (!last.socket->may_receive()) {
        const typename socket_type::waiting turn(*last.socket, src.source());
        co_await io::pause_until(*timers_, until, src.token());
        continue;
      }
    }
    vtr::lease rl = answer_is_here(last) ? vtr::lease() : pool_->try_acquire();
    if (!answer_is_here(last) && rl.empty()) {
      ++stats_.no_buffer;
      a.kind = outcome::no_resources;
      co_return a;
    }
    auto got = co_await last.socket->receive_from(std::move(rl), src.token());
    if constexpr (shares_ports)
      if (last.socket->is_for_another(got))
        continue;
    if (!got.status) {
      if (ran_short(got.status.error())) {
        a.kind = outcome::no_resources;
        co_return a;
      }
      if (got.status.error() != io::error::canceled) { // a socket error: wait the attempt out
        last.socket.reset();
        co_await wait_out(until, stop);
      }
      break;
    }
    // From the server we asked, at its port (RFC 5452 9.1).
    if (!(got.status->source == server)) {
      ++stats_.ignored;
      continue;
    }
    const auto said = read_answer(got.buffer.bytes(), last, q, type);
    if (!said) {
      ++stats_.ignored;
      continue;
    }
    last.socket.reset(); // it has replied: asked again, it gets a new question
    if constexpr (has_order)
      if (const auto known = place_of(server); known < server_count_)
        order_.heard(known);
    if constexpr (has_edns)
      if (without_record_now(last, got.buffer, *said)) {
        if constexpr (watches<W>)
          watch->waited();
        co_return co_await ask(last, server, q, type, wait, stop, watch);
      }
    if (said->truncated) {
      ++stats_.truncated;
      if constexpr (has_tcp) { // the same question over TCP (RFC 7766 5, RFC 1123 6.1.3.2)
        got.buffer.reset();    // before the retry takes one
        a = co_await ask_tcp(server, q, type, wait, stop);
        a.asked = true;
        co_return a;
      }
      a.kind = outcome::failure; // without TCP: another server may answer in full
      co_return a;
    }
    co_return judge(*said, type, last.first_sent);
  }
  // A lookup that ends early tells of a silent server too, once half the time is over: with a
  // limit under `timeout` no server would ever be found to be silent. One that had less of it since
  // the question left is as one that was not asked: no failure is remembered.
  a.asked = timers_->now() >= sent + wait / 2;
  if constexpr (has_order)
    if (const auto known = place_of(server); a.asked && known < server_count_)
      order_.missed(known, timers_->now());
  ++stats_.timeouts;
  co_return a;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::judge(const response& r,
                                                                     std::uint16_t type,
                                                                     time::instant sent) noexcept
    -> attempt {
  attempt a;
  a.kind = outcome::failure;
  if (r.code != rcode::no_error && r.code != rcode::name_error) {
    ++stats_.server_failures;
    return a;
  }
  // No addresses and no SOA, with NS records (a referral) or from a server that does not
  // recurse (RA clear: a lame or authoritative-only server): no answer to cache, and the
  // next server may have one (RFC 2308 2.2, RFC 1034 5.3.3).
  if (r.code == rcode::no_error && r.count == 0 && !r.negative_ttl &&
      (r.referral || !r.recursion_available)) {
    ++stats_.referrals;
    return a;
  }
  ++stats_.answers;
  a.kind = outcome::answer;
  a.answer = make_result(r, type, sent);
  return a;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask_tcp(
    endpoint server, const name& q, std::uint16_t type, time::duration wait, io::cancel_token stop)
    -> vtr::task<attempt>
  requires has_tcp
{
  attempt a;
  a.kind = outcome::failure;
  ++tcp_stats_.queries;
  io::linked_cancel_source src(stop);
  typename Timers::deadline dl(*timers_, src.source(), timers_->now() + wait);
  vtr::lease l = pool_->try_acquire();
  if (l.empty()) {
    ++stats_.no_buffer;
    a.kind = outcome::no_resources;
    co_return a;
  }
  const auto id = static_cast<std::uint16_t>(rng_.next32());
  const std::size_t n = l.tailroom() > 2 ? build_query(l.spare().subspan(2), id, q, type) : 0;
  if (n == 0) {
    ++tcp_stats_.failures;
    co_return a;
  }
  store_be16(l.spare().data(), static_cast<std::uint16_t>(n));
  l.commit(static_cast<std::uint32_t>(n + 2));
  const time::instant sent = timers_->now();
  auto conn = co_await streams_->connect(server, src.token());
  if (!conn) {
    a.kind = ran_short(conn.error()) ? outcome::no_resources : tcp_failed(src, stop);
    co_return a;
  }
  auto&& f = coroutine_frame_allocator();
  auto w =
      co_await io::write_all(std::allocator_arg, f, *conn, std::move(l), src.token(), io::flush);
  if (!w.status) {
    a.kind = ran_short(w.status.error()) ? outcome::no_resources : tcp_failed(src, stop);
    co_return a;
  }
  // The answer: its length, then that many bytes, into the same lease.
  l = std::move(w.buffer);
  l.clear();
  std::size_t want = 2;
  bool have_length = false;
  while (l.size() < want) {
    auto c = co_await conn->read(std::move(l), src.token());
    l = std::move(c.buffer);
    if (!c.status || *c.status == 0) { // an error, a timeout, or the end of the stream
      a.kind =
          !c.status && ran_short(c.status.error()) ? outcome::no_resources : tcp_failed(src, stop);
      co_return a;
    }
    if (!have_length && l.size() >= 2) {
      have_length = true;
      const std::size_t len = load_be16(l.bytes().data());
      if (len < 12) { // shorter than a header: not a DNS message
        a.kind = tcp_failed(src, stop);
        co_return a;
      }
      if (len + 2 > l.capacity()) { // past what this lease can hold
        ++tcp_stats_.too_long;
        a.kind = tcp_failed(src, stop);
        co_return a;
      }
      want = len + 2;
    }
  }
  auto r = parse_response(l.bytes().subspan(2, want - 2), id, q, type);
  if (!r || r->truncated) { // not the answer to this query, or truncated over TCP too
    ++tcp_stats_.failures;
    co_return a;
  }
  co_return judge(*r, type, sent);
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::tcp_failed(
    io::linked_cancel_source& src, io::cancel_token stop) noexcept -> outcome {
  ++tcp_stats_.failures;
  if (src.token().requested() && !stop.requested()) {
    ++tcp_stats_.timeouts;
    return outcome::timeout;
  }
  return outcome::failure;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
result resolver<Sockets, Timers, Slots, Frames, Streams, Order>::make_result(
    const response& r, std::uint16_t type, time::instant sent) const noexcept {
  result out;
  out.type = type;
  std::uint32_t ttl;
  if (r.count > 0) {
    out.code = status::ok;
    out.count = r.count;
    out.addresses = r.addresses;
    ttl = std::min(r.ttl, cfg_.max_ttl);
  } else {
    out.code = r.code == rcode::name_error ? status::no_such_name : status::no_data;
    ttl = std::min(r.negative_ttl.value_or(0), cfg_.max_negative_ttl); // no SOA: not cached
  }
  // TTLs count from when the query went out (RFC 1035 7.3 caches by the time received;
  // the earlier instant never overstays).
  out.expires = sent + time::seconds(ttl);
  return out;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::find(const name& q,
                                                                    std::uint16_t type) noexcept
    -> entry* {
  for (auto& e : cache_)
    if (e.type == type && equal(e.q, q))
      return &e;
  return nullptr;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::make_room(bool failure) noexcept
    -> entry& {
  const time::instant now = timers_->now();
  entry* out = nullptr;
  for (auto& e : cache_) {
    if (!e.used() || !(now < e.answer.expires))
      return e;
    const bool before = out && e.answer.expires < out->answer.expires;
    const bool other_kind = out && failure && (e.held != 0) != (out->held != 0);
    if (!out || (other_kind ? e.held != 0 : before))
      out = &e;
  }
  ++stats_.evictions;
  return *out;
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
void resolver<Sockets, Timers, Slots, Frames, Streams, Order>::store(const name& q,
                                                                     std::uint16_t type,
                                                                     const result& r) noexcept {
  entry* known = find(q, type);
  if (Slots == 0 || !(timers_->now() < r.expires)) { // TTL 0: used once, not kept (RFC 1035 3.2.1)
    if (known && known->held != 0)
      known->type = 0; // but the servers answer again
    return;
  }
  entry& slot = known ? *known : make_room(false);
  slot = {.q = q, .type = type, .held = 0, .answer = r};
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
void resolver<Sockets, Timers, Slots, Frames, Streams, Order>::remember(
    const name& q, std::uint16_t type, result& r, time::instant until,
    std::uint8_t place) noexcept {
  const time::instant now = timers_->now();
  entry* known = find(q, type);
  if (known && now < known->answer.expires) { // what a lookup beside this one was told
    if (known->held != 0) {
      r.expires = std::min(known->answer.expires, until);
      if (is_no(r.code)) { // it says more than a failure
        known->no_from = place;
        known->answer = r;
      }
    }
    return;
  }
  std::uint32_t held = cfg_.failure_ttl;
  if (known && known->held != 0 &&
      now < known->answer.expires + time::seconds(cfg_.max_failure_ttl))
    held = std::min<std::uint32_t>(2u * known->held, cfg_.max_failure_ttl);
  r.expires = std::min(now + time::seconds(held), until);
  entry& slot = known ? *known : make_room(true);
  slot = {.q = q,
          .type = type,
          .held = static_cast<std::uint16_t>(held),
          .no_from = place,
          .answer = r};
}

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
void resolver<Sockets, Timers, Slots, Frames, Streams, Order>::doubt_later_ones(
    const endpoint& server) noexcept {
  const std::size_t place = place_of(server);
  const time::instant now = timers_->now();
  for (entry& each : cache_)
    if (each.no_from > place && now < each.answer.expires)
      each.answer.expires = now;
}

template <class Resolver>
vtr::task<std::optional<located<typename Resolver::endpoint>>>
named_endpoint<Resolver>::resolve(io::cancel_token stop) {
  constexpr bool v6 = std::is_same_v<endpoint, io::ipv6_endpoint>;
  auto a = co_await r_->resolve(host_, v6 ? type_aaaa : type_a, stop);
  if constexpr (v6) {
    // A name with only IPv4 addresses: the dual-stack socket reaches one at its mapped
    // address.
    if (a.code == status::no_data) {
      a = co_await r_->resolve(host_, type_a, stop);
      if (a.code != status::ok || a.count == 0)
        co_return std::nullopt;
      co_return located<endpoint>{{io::ipv6_address::mapped(a.v4(0)), port_}, a.expires};
    }
  }
  if (a.code != status::ok || a.count == 0)
    co_return std::nullopt;
  if constexpr (v6)
    co_return located<endpoint>{{a.v6(0), port_}, a.expires};
  else
    co_return located<endpoint>{{a.v4(0), port_}, a.expires};
}

template <class Resolver>
vtr::task<std::optional<located_set>> named_pool<Resolver>::resolve_all(std::span<endpoint> out,
                                                                        io::cancel_token stop) {
  constexpr bool v6 = std::is_same_v<endpoint, io::ipv6_endpoint>;
  located_set got;
  bool any = false;
  if constexpr (v6) {
    const auto six = co_await r_->resolve(host_, type_aaaa, stop);
    if (six.code == status::ok)
      for (std::size_t i = 0; i < six.count && got.count < out.size(); ++i) {
        out[got.count++] = endpoint{six.v6(i), port_};
        got.expires = six.expires;
        any = true;
      }
  }
  // One that has addresses does not wait until a machine has an address of the other family.
  constexpr bool may_wait = requires { r_->resolve_more(host_, type_a, stop); };
  result four;
  if constexpr (v6 && may_wait) {
    if (got.count != 0)
      four = co_await r_->resolve_more(host_, type_a, stop);
    else
      four = co_await r_->resolve(host_, type_a, stop);
  } else {
    four = co_await r_->resolve(host_, type_a, stop);
  }
  if (four.code == status::ok)
    for (std::size_t i = 0; i < four.count && got.count < out.size(); ++i) {
      if constexpr (v6)
        out[got.count++] = endpoint{io::ipv6_address::mapped(four.v4(i)), port_};
      else
        out[got.count++] = endpoint{four.v4(i), port_};
      if (!any || four.expires < got.expires)
        got.expires = four.expires;
      any = true;
    }
  if (got.count == 0)
    co_return std::nullopt;
  co_return got;
}

} // namespace vtr::dns
