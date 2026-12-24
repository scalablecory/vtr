// The bodies of dhcp6's codec (`parse`, `build` and the option walkers they use) and of
// dhcp6::client's member functions (vtr/dhcp6/dhcp6.hpp, which declares them with their
// contracts). Part of dhcp6.hpp, which includes it at its end; included first, it includes
// dhcp6.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/dhcp6/dhcp6.hpp> // IWYU pragma: keep

namespace vtr::dhcp6 {

namespace detail {
// Walks the options in `d`; calls f(code, value) for each. False if one is cut short.
template <class F>
bool for_each_option(std::span<const std::byte> d, F&& f) noexcept {
  std::size_t i = 0;
  while (i < d.size()) {
    if (d.size() - i < 4)
      return false;
    const std::uint16_t code = load_be16(d.data() + i);
    const std::uint16_t len = load_be16(d.data() + i + 2);
    if (d.size() - i - 4 < len)
      return false;
    f(code, d.subspan(i + 4, len));
    i += 4 + std::size_t{len};
  }
  return true;
}

inline std::optional<status> parse_status(std::span<const std::byte> v) noexcept {
  if (v.size() < 2)
    return std::nullopt;
  return static_cast<status>(load_be16(v.data()));
}

// Whether a server may give a host `a`: not the unspecified, loopback or an IPv4-mapped
// address (RFC 4291 2.5.2, 2.5.3, 2.5.5.2), multicast, or a link-local one, which the host
// makes itself.
inline bool host_address(const io::ipv6_address& a) noexcept {
  return !a.is_any() && !a.is_loopback() && !a.is_v4_mapped() && !a.is_multicast() &&
         !a.is_link_local();
}

inline void parse_ia(std::span<const std::byte> v, message& m) noexcept {
  m.has_ia = true;
  m.t1 = load_be32(v.data() + 4);
  m.t2 = load_be32(v.data() + 8);
  (void)for_each_option(v.subspan(12), [&](std::uint16_t code, std::span<const std::byte> o) {
    if (code == option::status_code) {
      if (!m.ia_status)
        m.ia_status = parse_status(o);
      return;
    }
    if (code != option::ia_addr || o.size() < 24)
      return;
    io::ipv6_address a;
    std::memcpy(a.bytes.data(), o.data(), 16);
    const std::uint32_t pref = load_be32(o.data() + 16), valid = load_be32(o.data() + 20);
    if (pref > valid) // RFC 8415 21.6: MUST discard
      return;
    if (valid == 0) {
      m.address_withdrawn = true;
      m.withdrawn = a;
      return;
    }
    std::optional<status> st;
    if (!for_each_option(o.subspan(24), [&](std::uint16_t c, std::span<const std::byte> x) {
          if (c == option::status_code && !st)
            st = parse_status(x);
        }))
      return;
    if (m.has_address || (st && *st != status::success))
      return;
    if (!host_address(a))
      return;
    m.has_address = true;
    m.address = a;
    m.preferred = pref;
    m.valid = valid;
  });
  // RFC 8415 21.4: an IA_NA with T1 above T2, both nonzero, is discarded.
  if (m.t1 > m.t2 && m.t2 != 0) {
    m.has_ia = false;
    m.has_address = false;
    m.ia_status.reset();
  }
}
} // namespace detail

inline std::optional<message> parse(std::span<const std::byte> d, std::uint32_t iaid) noexcept {
  if (d.size() < 4)
    return std::nullopt;
  message m;
  const auto t = static_cast<std::uint8_t>(d[0]);
  if (t != 2 && t != 7 && t != 10)
    return std::nullopt;
  m.type = static_cast<message_type>(t);
  m.xid = (std::uint32_t{static_cast<std::uint8_t>(d[1])} << 16) |
          (std::uint32_t{static_cast<std::uint8_t>(d[2])} << 8) | static_cast<std::uint8_t>(d[3]);
  bool ia_taken = false;
  const bool ok =
      detail::for_each_option(d.subspan(4), [&](std::uint16_t code, std::span<const std::byte> v) {
        switch (code) {
        case option::client_id:
        case option::server_id: {
          duid& out = code == option::client_id ? m.client_id : m.server_id;
          if (out.empty() && v.size() >= 2 && v.size() <= max_duid) {
            std::memcpy(out.bytes.data(), v.data(), v.size());
            out.size = static_cast<std::uint8_t>(v.size());
          }
          break;
        }
        case option::ia_na:
          if (!ia_taken && v.size() >= 12 && load_be32(v.data()) == iaid) {
            ia_taken = true;
            detail::parse_ia(v, m);
          }
          break;
        case option::preference:
          if (v.size() == 1)
            m.preference = static_cast<std::uint8_t>(v[0]);
          break;
        case option::status_code:
          if (!m.status_code)
            m.status_code = detail::parse_status(v);
          break;
        case option::dns_servers:
          if (v.size() % 16 == 0 && m.dns_count == 0)
            for (std::size_t i = 0; i < v.size() && m.dns_count < max_dns_servers; i += 16)
              std::memcpy(m.dns[m.dns_count++].bytes.data(), v.data() + i, 16);
          break;
        case option::information_refresh_time:
          if (v.size() == 4)
            m.refresh_time = load_be32(v.data());
          break;
        case option::sol_max_rt:
        case option::inf_max_rt:
          if (v.size() == 4) {
            const std::uint32_t x = load_be32(v.data());
            if (x >= 60 && x <= 86400) // RFC 8415 21.24, 21.25: others are ignored
              (code == option::sol_max_rt ? m.sol_max_rt : m.inf_max_rt) = x;
          }
          break;
        case option::rapid_commit:
          m.rapid_commit = true;
          break;
        default:
          break;
        }
      });
  if (!ok)
    return std::nullopt;
  return m;
}

inline std::size_t build(std::span<std::byte> out, const request_fields& f) noexcept {
  std::byte* p = out.data();
  p[0] = static_cast<std::byte>(f.type);
  p[1] = static_cast<std::byte>(f.xid >> 16);
  p[2] = static_cast<std::byte>(f.xid >> 8);
  p[3] = static_cast<std::byte>(f.xid);
  std::size_t i = 4;
  auto head = [&](std::uint16_t code, std::size_t len) {
    store_be16(p + i, code);
    store_be16(p + i + 2, static_cast<std::uint16_t>(len));
    i += 4;
  };
  head(option::client_id, f.client->size);
  std::memcpy(p + i, f.client->bytes.data(), f.client->size);
  i += f.client->size;
  if (f.server) {
    head(option::server_id, f.server->size);
    std::memcpy(p + i, f.server->bytes.data(), f.server->size);
    i += f.server->size;
  }
  head(option::elapsed_time, 2);
  store_be16(p + i, f.elapsed_cs);
  i += 2;
  // The Option Request option (21.7): DNS servers in every message that may get a Reply
  // with configuration, and the retransmission limit of the exchange it starts
  // (18.2.1, 18.2.6: SOL_MAX_RT for the stateful messages, INF_MAX_RT and the refresh time
  // for an Information-request). Release and Decline ask for none.
  if (f.type != message_type::release && f.type != message_type::decline) {
    const bool info = f.type == message_type::information_request;
    head(option::oro, info ? 6 : 4);
    store_be16(p + i, option::dns_servers);
    store_be16(p + i + 2, info ? option::inf_max_rt : option::sol_max_rt);
    if (info)
      store_be16(p + i + 4, option::information_refresh_time);
    i += info ? 6 : 4;
  }
  if (f.ia) {
    const bool with_address = !f.address.is_any();
    head(option::ia_na, 12 + (with_address ? 28 : 0));
    store_be32(p + i, f.iaid);
    store_be32(p + i + 4, 0); // T1 and T2 0: the server's choice (21.4)
    store_be32(p + i + 8, 0);
    i += 12;
    if (with_address) {
      head(option::ia_addr, 24);
      std::memcpy(p + i, f.address.bytes.data(), 16);
      store_be32(p + i + 16, 0);
      store_be32(p + i + 20, 0);
      i += 24;
    }
  }
  return i;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
void client<Socket, Timers, Host, Frames>::link_changed(bool up) noexcept {
  ++stats_.link_changes;
  if (!up || !running_)
    return;
  link_returned_ = true;
  if (wake_)
    wake_->request_cancel();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<void> client<Socket, Timers, Host, Frames>::run(io::cancel_token stop) {
  running_ = true;
  state_frames frames(frames_.get());
  while (!stop.requested()) {
    io::linked_cancel_source phase(stop);
    wake_ = &phase.source();
    const io::cancel_token t = phase.token();
    if (bound_) {
      if (state_ == state::confirming)
        co_await do_confirm(std::allocator_arg, frames, t);
      else
        co_await do_bound(std::allocator_arg, frames, t);
    } else if (host_->managed()) {
      co_await do_acquire(std::allocator_arg, frames, t);
    } else if (host_->other()) {
      co_await do_information(std::allocator_arg, frames, t);
    } else {
      state_ = state::idle;
      co_await wait_out(time::instant::max(), t);
    }
    wake_ = nullptr;
    if (link_returned_ && !stop.requested()) {
      link_returned_ = false;
      if (bound_)
        state_ = state::confirming;
    }
  }
  running_ = false;
  if (bound_) {
    if (cfg_.release_on_stop) {
      ++stats_.releases;
      request_fields f = fields(message_type::release, next_xid());
      f.server = &lease_.server;
      f.ia = true;
      f.address = lease_.address;
      co_await send(f);
      (void)co_await timers_->sleep_until(timers_->now() + cfg_.release_linger);
    }
    unbind();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
bool client<Socket, Timers, Host, Frames>::take_token() noexcept {
  if (cfg_.rate_limit == 0)
    return true;
  const time::instant now = timers_->now();
  const std::int64_t cost = cfg_.rate_window.ns / cfg_.rate_limit;
  const std::int64_t full = cost * cfg_.rate_limit;
  if (!bucket_started_) {
    bucket_started_ = true;
    bucket_ns_ = full;
  } else {
    bucket_ns_ = std::min(full, bucket_ns_ + (now - bucket_at_).ns);
  }
  bucket_at_ = now;
  if (bucket_ns_ < cost)
    return false;
  bucket_ns_ -= cost;
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<bool> client<Socket, Timers, Host, Frames>::send(const request_fields& f) {
  if (!take_token()) {
    ++stats_.rate_limited;
    co_return false;
  }
  vtr::lease l = pool_->try_acquire();
  if (l.empty() || l.spare().size() < max_request_size)
    co_return false;
  const std::size_t n = build(l.spare(), f);
  l.commit(static_cast<std::uint32_t>(n));
  auto r = co_await sock_->send_to(std::move(l), {all_servers, server_port});
  co_return r.status.has_value();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<std::optional<message>>
client<Socket, Timers, Host, Frames>::receive(std::uint32_t xid, message_type want,
                                              time::instant until, io::cancel_token stop) {
  while (!stop.requested() && timers_->now() < until) {
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(*timers_, src.source(), until);
    vtr::lease l = pool_->try_acquire();
    if (l.empty()) {
      ++stats_.receive_no_buffer;
      co_await wait_out(until, stop);
      co_return std::nullopt;
    }
    auto c = co_await sock_->receive_from(std::move(l), src.token());
    if (!c.status) {
      if (c.status.error() != io::error::canceled) {
        ++stats_.receive_errors;
        co_await wait_out(until, stop);
      }
      co_return std::nullopt;
    }
    // RFC 8415 16.3, 16.10: the transaction ID, a Server Identifier, and our Client
    // Identifier, or the message is discarded.
    auto m = parse(c.buffer.bytes(), cfg_.iaid);
    if (m && m->type == want && m->xid == xid && !m->server_id.empty() && m->client_id == duid_)
      co_return m;
    ++stats_.ignored;
  }
  co_return std::nullopt;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<std::optional<message>>
client<Socket, Timers, Host, Frames>::transact(request_fields f, message_type want, retrans r,
                                               io::cancel_token stop) {
  const time::instant started = timers_->now();
  std::optional<message> best;
  time::duration rt = jitter(r.irt, r.collect);
  for (unsigned sent = 0; !stop.requested(); ++sent) {
    const time::instant now = timers_->now();
    if ((r.mrc != 0 && sent >= r.mrc) || now >= r.end)
      co_return std::nullopt;
    const std::int64_t cs = (now - started).ns / 10'000'000;
    f.elapsed_cs = static_cast<std::uint16_t>(std::min<std::int64_t>(cs, 0xffff));
    co_await send(f);
    const time::instant until = std::min(r.end, now + rt);
    while (!stop.requested()) {
      auto m = co_await receive(f.xid, want, until, stop);
      if (!m)
        break;
      if (want == message_type::advertise) {
        // SOL_MAX_RT is taken from any Advertise for us, even one discarded (18.2.9).
        if (m->sol_max_rt) {
          sol_max_rt_ = time::seconds(*m->sol_max_rt);
          r.mrt = sol_max_rt_;
          if (rt > r.mrt)
            rt = jitter(r.mrt);
        }
        if (!m->has_address || m->status_code == status::no_addrs_avail) {
          ++stats_.ignored;
          continue;
        }
        ++stats_.advertises;
        if (!r.collect || sent > 0 || m->preference == 255)
          co_return m;
        if (!best || m->preference > best->preference)
          best = m;
        continue;
      }
      // RFC 8415 18.2.10.1, of a Reply to a Renew or Rebind without our IA: "the client MUST
      // rate-limit its transmissions (see Section 14.1) and MAY just wait for the normal
      // retransmission time (as if the Reply message had not been received)". It waits.
      if (!m->has_ia && (f.type == message_type::renew || f.type == message_type::rebind)) {
        ++stats_.ignored;
        continue;
      }
      co_return m;
    }
    if (best)
      co_return best;
    // RT = 2 RTprev + RAND RTprev, capped by MRT + RAND MRT.
    rt = jitter(rt) + rt;
    if (r.mrt > time::duration::zero() && rt > r.mrt)
      rt = jitter(r.mrt);
  }
  co_return std::nullopt;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
bool client<Socket, Timers, Host, Frames>::take_lease(const message& m,
                                                      time::instant sent) noexcept {
  if (!m.has_address)
    return false;
  lease l;
  l.address = m.address;
  l.preferred = m.preferred;
  l.valid = m.valid;
  l.obtained = sent;
  l.server = m.server_id;
  // T1 or T2 of 0 leaves the time to us (RFC 8415 14.2), but not to transmit at once:
  // a second at least, so a preferred lifetime of 0 or 1 s renews once a second, not in
  // a loop (14.1's rate limit bounds the rest; decided by Claude under the delegation:
  // 21.4's fractions with a one-second floor).
  const auto part = [&](std::uint32_t num, std::uint32_t den) {
    return m.preferred == infinity
               ? infinity
               : std::max<std::uint32_t>(
                     1, static_cast<std::uint32_t>(std::uint64_t{m.preferred} * num / den));
  };
  l.t1 = m.t1 != 0 ? m.t1 : part(1, 2);
  l.t2 = m.t2 != 0 ? m.t2 : part(4, 5);
  if (l.t1 > l.t2)
    l.t1 = l.t2;
  lease_ = l;
  take_other(m);
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
void client<Socket, Timers, Host, Frames>::take_other(const message& m) noexcept {
  if (m.sol_max_rt)
    sol_max_rt_ = time::seconds(*m.sol_max_rt);
  if (m.inf_max_rt)
    inf_max_rt_ = time::seconds(*m.inf_max_rt);
  other_config o;
  o.dns = m.dns;
  o.dns_count = m.dns_count;
  other_ = o;
  host_->configure(other_);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<void> client<Socket, Timers, Host, Frames>::do_acquire(std::allocator_arg_t,
                                                                 state_frames&,
                                                                 io::cancel_token stop) {
  state_ = state::soliciting;
  // SOL_MAX_DELAY (18.2.1): a random wait of up to 1 s before the first Solicit.
  co_await wait_out(timers_->now() + random_below(time::seconds(1)), stop);
  if (stop.requested() || !host_->managed())
    co_return;
  ++stats_.solicits;
  request_fields f = fields(message_type::solicit, next_xid());
  f.ia = true;
  auto adv =
      co_await transact(f, message_type::advertise,
                        {time::seconds(1), sol_max_rt_, 0, time::instant::max(), true}, stop);
  if (!adv)
    co_return;
  state_ = state::requesting;
  if (!co_await request(adv->server_id, adv->address, stop)) {
    co_await wait_out(timers_->now() + cfg_.failure_wait, stop);
    co_return;
  }
  // DAD before use (RFC 8415 18.2.10.1): the host has the address tentative until DAD
  // ends; its verdict is read only then.
  state_ = state::checking;
  co_await wait_out(timers_->now() + cfg_.dad_wait, stop);
  while (!stop.requested() && host_->tentative(lease_.address))
    co_await wait_out(timers_->now() + cfg_.dad_poll, stop);
  if (stop.requested())
    co_return; // run() releases it
  if (host_->duplicate(lease_.address)) {
    ++stats_.declines;
    const duid server = lease_.server; // unbind() clears the lease
    request_fields d = fields(message_type::decline, next_xid());
    d.server = &server;
    d.ia = true;
    d.address = lease_.address;
    unbind();
    // DEC_TIMEOUT 1 s, DEC_MAX_RC 4 (18.2.8).
    (void)co_await transact(d, message_type::reply, {time::seconds(1), {}, 4}, stop);
    co_await wait_out(timers_->now() + cfg_.failure_wait, stop);
    co_return;
  }
  state_ = state::bound;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<bool> client<Socket, Timers, Host, Frames>::request(duid server, io::ipv6_address addr,
                                                              io::cancel_token stop) {
  ++stats_.requests;
  request_fields f = fields(message_type::request, next_xid());
  f.server = &server;
  f.ia = true;
  f.address = addr;
  const time::instant sent = timers_->now();
  auto m =
      co_await transact(f, message_type::reply, {time::seconds(1), time::seconds(30), 10}, stop);
  if (!m || !take_lease(*m, sent))
    co_return false;
  ++stats_.replies;
  host_->bind(lease_);
  bound_ = true;
  co_return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<void> client<Socket, Timers, Host, Frames>::do_bound(std::allocator_arg_t, state_frames&,
                                                               io::cancel_token stop) {
  state_ = state::bound;
  const time::instant expiry = lease_.valid_until();
  const time::instant t1 = std::min(lease::after(lease_.obtained, lease_.t1), expiry);
  const time::instant t2 = std::min(lease::after(lease_.obtained, lease_.t2), expiry);
  co_await wait_out(t1, stop);
  if (stop.requested())
    co_return;
  if (timers_->now() < t2) {
    // REN_TIMEOUT 10 s, REN_MAX_RT 600 s, MRD the time to T2 (18.2.4).
    state_ = state::renewing;
    ++stats_.renews;
    if (co_await refresh(message_type::renew, t2, stop) || stop.requested() || !bound_)
      co_return;
  }
  if (timers_->now() < expiry) {
    // REB_TIMEOUT 10 s, REB_MAX_RT 600 s, MRD the time to expiry (18.2.5).
    state_ = state::rebinding;
    ++stats_.rebinds;
    if (co_await refresh(message_type::rebind, expiry, stop) || stop.requested() || !bound_)
      co_return;
  }
  if (timers_->now() >= expiry) {
    ++stats_.expirations;
    unbind();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<bool> client<Socket, Timers, Host, Frames>::refresh(message_type t, time::instant end,
                                                              io::cancel_token stop) {
  request_fields f = fields(t, next_xid());
  const duid server = lease_.server;
  if (t == message_type::renew)
    f.server = &server;
  f.ia = true;
  f.address = lease_.address;
  const time::instant sent = timers_->now();
  auto m = co_await transact(f, message_type::reply,
                             {time::seconds(10), time::seconds(600), 0, end}, stop);
  if (!m)
    co_return false;
  co_return co_await take_refresh(*m, t, sent, stop);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<bool> client<Socket, Timers, Host, Frames>::take_refresh(const message& m, message_type t,
                                                                   time::instant sent,
                                                                   io::cancel_token stop) {
  // NoBinding to a Renew: the server lost the binding; a Request recreates it (18.2.10.1).
  if (m.ia_status == status::no_binding && t == message_type::renew) {
    ++stats_.no_binding;
    const io::ipv6_address a = lease_.address;
    co_return co_await request(m.server_id, a, stop);
  }
  if (m.has_address && m.address == lease_.address) {
    const lease old = lease_;
    if (!take_lease(m, sent)) {
      lease_ = old;
      co_return false;
    }
    ++stats_.replies;
    host_->bind(lease_);
    co_return true;
  }
  // The server withdrew the address, gave another, or answered without one: the
  // binding is gone (18.2.10.1); start over.
  if (m.has_ia || (m.address_withdrawn && m.withdrawn == lease_.address)) {
    ++stats_.withdrawn;
    unbind();
  }
  co_return false;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<void> client<Socket, Timers, Host, Frames>::do_confirm(std::allocator_arg_t,
                                                                 state_frames&,
                                                                 io::cancel_token stop) {
  ++stats_.confirms;
  co_await wait_out(timers_->now() + random_below(time::seconds(1)), stop);
  if (stop.requested())
    co_return;
  request_fields f = fields(message_type::confirm, next_xid());
  f.ia = true;
  f.address = lease_.address;
  auto m = co_await transact(
      f, message_type::reply,
      {time::seconds(1), time::seconds(4), 0, timers_->now() + time::seconds(10)}, stop);
  if (stop.requested())
    co_return;
  state_ = state::bound;
  if (m && m->status_code == status::not_on_link) {
    ++stats_.withdrawn;
    unbind();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host, class Frames>
vtr::task<void> client<Socket, Timers, Host, Frames>::do_information(std::allocator_arg_t,
                                                                     state_frames&,
                                                                     io::cancel_token stop) {
  state_ = state::information;
  co_await wait_out(timers_->now() + random_below(time::seconds(1)), stop);
  if (stop.requested() || host_->managed() || !host_->other())
    co_return;
  ++stats_.information_requests;
  auto m = co_await transact(fields(message_type::information_request, next_xid()),
                             message_type::reply, {time::seconds(1), inf_max_rt_}, stop);
  if (!m)
    co_return;
  ++stats_.replies;
  take_other(*m);
  std::uint32_t refresh = m->refresh_time.value_or(86400);
  if (refresh < 600)
    refresh = 600;
  co_await wait_out(lease::after(timers_->now(), refresh), stop);
}

} // namespace vtr::dhcp6
