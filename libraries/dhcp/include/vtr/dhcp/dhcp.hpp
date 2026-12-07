// DHCPv4 client (RFC 2131, options RFC 2132), generic over a datagram socket bound to port
// 68 and a timer service. The host (interface) is reached through the `dhcp_host` concept:
// it applies and removes the lease and probes the offered address for conflicts (RFC 5227
// as required by RFC 2131 section 2.2).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dhcp {

enum class message_type : std::uint8_t {
  discover = 1,
  offer = 2,
  request = 3,
  decline = 4,
  ack = 5,
  nak = 6,
  release = 7,
  inform = 8
};

struct lease_info {
  io::ipv4_address address{};
  std::uint8_t prefix_length = 0;
  io::ipv4_address router{};
  io::ipv4_address dns{};
  io::ipv4_address server{};
  time::duration lease_time{};
  time::duration t1{}, t2{};
  time::instant obtained{};
};

// --- codec ----------------------------------------------------------------------------------
inline constexpr std::size_t fixed_size = 236;
inline constexpr std::uint32_t magic_cookie = 0x63825363;
inline constexpr std::uint16_t server_port = 67, client_port = 68;

struct message {
  std::uint8_t op = 0;
  std::uint32_t xid = 0;
  std::uint16_t flags = 0;
  io::ipv4_address ciaddr{}, yiaddr{}, siaddr{};
  io::mac_address chaddr{};
  std::optional<message_type> type;
  std::optional<io::ipv4_address> server_id, subnet_mask, router, dns, requested;
  std::optional<std::uint32_t> lease_seconds, t1_seconds, t2_seconds;
};

inline std::uint8_t prefix_from_mask(io::ipv4_address m) noexcept {
  std::uint8_t n = 0;
  for (std::uint32_t v = m.value; v & 0x80000000u; v <<= 1)
    ++n;
  return n;
}

// Parses a BOOTREPLY. Option overload (52) is not supported: such messages are rejected.
inline std::optional<message> parse(std::span<const std::byte> d) noexcept {
  if (d.size() < fixed_size + 4 || load_be32(d.data() + fixed_size) != magic_cookie)
    return std::nullopt;
  if (d[1] != std::byte{1} || d[2] != std::byte{6})
    return std::nullopt;
  message m;
  m.op = std::to_integer<std::uint8_t>(d[0]);
  m.xid = load_be32(d.data() + 4);
  m.flags = load_be16(d.data() + 10);
  m.ciaddr = {load_be32(d.data() + 12)};
  m.yiaddr = {load_be32(d.data() + 16)};
  m.siaddr = {load_be32(d.data() + 20)};
  std::memcpy(m.chaddr.bytes.data(), d.data() + 28, 6);
  auto addr = [](std::span<const std::byte> v) { return io::ipv4_address{load_be32(v.data())}; };
  for (std::size_t i = fixed_size + 4; i < d.size();) {
    const auto code = std::to_integer<std::uint8_t>(d[i]);
    if (code == 255)
      break;
    if (code == 0) {
      ++i;
      continue;
    }
    if (i + 1 >= d.size())
      return std::nullopt;
    const std::size_t len = std::to_integer<std::size_t>(d[i + 1]);
    if (i + 2 + len > d.size())
      return std::nullopt;
    auto v = d.subspan(i + 2, len);
    switch (code) {
    case 53:
      if (len == 1)
        m.type = static_cast<message_type>(std::to_integer<std::uint8_t>(v[0]));
      break;
    case 54:
      if (len == 4)
        m.server_id = addr(v);
      break;
    case 1:
      if (len == 4)
        m.subnet_mask = addr(v);
      break;
    case 3:
      if (len >= 4)
        m.router = addr(v);
      break;
    case 6:
      if (len >= 4)
        m.dns = addr(v);
      break;
    case 50:
      if (len == 4)
        m.requested = addr(v);
      break;
    case 51:
      if (len == 4)
        m.lease_seconds = load_be32(v.data());
      break;
    case 58:
      if (len == 4)
        m.t1_seconds = load_be32(v.data());
      break;
    case 59:
      if (len == 4)
        m.t2_seconds = load_be32(v.data());
      break;
    case 52:
      return std::nullopt;
    default:
      break;
    }
    i += 2 + len;
  }
  return m;
}

// Builds a client message into `out` (at least 548 bytes); returns its size.
struct request_fields {
  message_type type = message_type::discover;
  std::uint32_t xid = 0;
  io::mac_address mac{};
  io::ipv4_address ciaddr{};
  std::optional<io::ipv4_address> requested, server_id;
  const char* hostname = nullptr;
  bool broadcast = true;
  std::uint16_t secs = 0;
};

inline std::size_t build(std::span<std::byte> out, const request_fields& f) noexcept {
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{1};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, f.xid);
  store_be16(out.data() + 8, f.secs);
  store_be16(out.data() + 10, f.broadcast ? 0x8000 : 0);
  store_be32(out.data() + 12, f.ciaddr.value);
  std::memcpy(out.data() + 28, f.mac.bytes.data(), 6);
  store_be32(out.data() + fixed_size, magic_cookie);
  std::size_t i = fixed_size + 4;
  auto opt = [&](std::uint8_t code, std::span<const std::byte> v) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(v.size()));
    std::memcpy(out.data() + i, v.data(), v.size());
    i += v.size();
  };
  const std::byte t[1] = {std::byte(static_cast<std::uint8_t>(f.type))};
  opt(53, t);
  std::byte id[7] = {std::byte{1}};
  std::memcpy(id + 1, f.mac.bytes.data(), 6);
  opt(61, id);
  std::byte a[4];
  if (f.requested) {
    store_be32(a, f.requested->value);
    opt(50, a);
  }
  if (f.server_id) {
    store_be32(a, f.server_id->value);
    opt(54, a);
  }
  if (f.type == message_type::discover || f.type == message_type::request) {
    const std::byte prl[] = {std::byte{1},  std::byte{3},  std::byte{6},
                             std::byte{51}, std::byte{58}, std::byte{59}};
    opt(55, prl);
    const std::byte maxsize[2] = {std::byte{0x05}, std::byte{0xdc}}; // 1500
    opt(57, maxsize);
  }
  if (f.hostname) {
    const std::size_t n = std::strlen(f.hostname);
    opt(12, std::as_bytes(std::span(f.hostname, n < 63 ? n : 63)));
  }
  out[i++] = std::byte{255};
  return i < 300 ? 300 : i; // BOOTP minimum
}

// --- client ----------------------------------------------------------------------------------
template <class H>
concept dhcp_host = requires(H& h, const lease_info& l, io::ipv4_address a) {
  h.bind(l);
  h.unbind();
  h.probe(a);
  { h.conflict() } -> std::same_as<bool>;
};

struct config {
  // Keys the client's generator for transaction IDs (RFC 2131 4.1: "random") and
  // retransmission jitter. From the platform entropy source; no default, so a composition
  // that forgets it does not compile.
  random::key seed;
  const char* hostname = nullptr;
  time::duration initial_retransmit = time::seconds(4); // RFC 2131 4.1
  time::duration max_retransmit = time::seconds(64);
  unsigned request_attempts = 4;
  time::duration probe_wait = time::seconds(1);
  time::duration decline_wait = time::seconds(10); // RFC 2131 3.1.5
};

enum class state : std::uint8_t {
  init,
  selecting,
  requesting,
  probing,
  bound,
  renewing,
  rebinding
};

struct client_stats {
  std::uint64_t discovers = 0, requests = 0, offers = 0, acks = 0, naks = 0, declines = 0,
                renewals = 0, rebinds = 0, expirations = 0, ignored = 0;
};

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host>
class client {
public:
  client(Socket& s, Timers& t, Host& h, io::mac_address mac, buffer_pool& pool,
         const config& c) noexcept
      : sock_(&s), timers_(&t), host_(&h), mac_(mac), pool_(&pool), cfg_(c), rng_(c.seed) {}

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] const lease_info& lease() const noexcept { return lease_; }
  [[nodiscard]] const client_stats& stats() const noexcept { return stats_; }

  // Runs the client until `stop` is canceled.
  vtr::task<void> run(io::cancel_token stop) {
    while (!stop.requested()) {
      switch (state_) {
      case state::init:
        co_await do_init(stop);
        break;
      case state::probing:
        co_await do_probe(stop);
        break;
      case state::bound:
        co_await do_bound(stop);
        break;
      default:
        state_ = state::init;
        break;
      }
    }
    if (state_ == state::bound || state_ == state::renewing || state_ == state::rebinding)
      host_->unbind();
  }

private:
  std::uint32_t next_xid() noexcept { return rng_.next32(); }
  time::duration backoff(unsigned attempt) noexcept {
    time::duration d = cfg_.initial_retransmit;
    for (unsigned i = 0; i < attempt && d < cfg_.max_retransmit; ++i)
      d = time::duration{d.ns * 2};
    if (d > cfg_.max_retransmit)
      d = cfg_.max_retransmit;
    // Uniform +/- 1 s randomization (RFC 2131 4.1).
    return d + time::microseconds(rng_.between(-1'000'000, 1'000'000));
  }

  vtr::task<bool> send(const request_fields& f, io::ipv4_endpoint to) {
    vtr::lease l = pool_->try_acquire();
    if (l.empty())
      co_return false;
    const std::size_t n = build(l.spare(), f);
    l.commit(static_cast<std::uint32_t>(n));
    auto r = co_await sock_->send_to(std::move(l), to);
    co_return r.status.has_value();
  }

  // Receives a reply matching xid, until `until`. nullopt on timeout or stop.
  vtr::task<std::optional<message>> receive(std::uint32_t xid, time::instant until,
                                            io::cancel_token stop) {
    while (!stop.requested() && timers_->now() < until) {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      vtr::lease l = pool_->try_acquire();
      if (l.empty())
        co_return std::nullopt;
      auto c = co_await sock_->receive_from(std::move(l), src.token());
      if (!c.status)
        co_return std::nullopt;
      auto m = parse(c.buffer.bytes());
      if (m && m->op == 2 && m->xid == xid && m->chaddr == mac_ && m->type)
        co_return m;
      ++stats_.ignored;
    }
    co_return std::nullopt;
  }

  bool take_lease(const message& m) noexcept {
    if (!m.server_id && !m.siaddr.value)
      return false;
    lease_info l;
    l.address = m.yiaddr;
    l.prefix_length = m.subnet_mask ? prefix_from_mask(*m.subnet_mask) : 24;
    l.router = m.router.value_or(io::ipv4_address{});
    l.dns = m.dns.value_or(io::ipv4_address{});
    l.server = m.server_id.value_or(m.siaddr);
    const std::uint32_t secs = m.lease_seconds.value_or(3600);
    l.lease_time = time::seconds(secs == 0xffffffffu ? 0x7fffffff : secs);
    l.t1 = m.t1_seconds ? time::seconds(*m.t1_seconds) : time::duration{l.lease_time.ns / 2};
    l.t2 = m.t2_seconds ? time::seconds(*m.t2_seconds) : time::duration{l.lease_time.ns / 8 * 7};
    l.obtained = request_sent_;
    if (l.address.is_any() || l.address.is_multicast() || l.address.is_broadcast())
      return false;
    lease_ = l;
    return true;
  }

  // INIT -> SELECTING -> REQUESTING; ends in PROBING (ACK) or back in INIT.
  vtr::task<void> do_init(io::cancel_token stop) {
    state_ = state::selecting;
    const std::uint32_t xid = next_xid();
    const time::instant started = timers_->now();
    std::optional<message> offer;
    for (unsigned attempt = 0; !offer && !stop.requested(); ++attempt) {
      ++stats_.discovers;
      request_fields f = make_fields(message_type::discover, xid);
      f.hostname = cfg_.hostname;
      f.secs = secs_since(started);
      co_await send(f, {io::ipv4_address::broadcast(), server_port});
      const time::instant until = timers_->now() + backoff(attempt);
      while (!stop.requested()) {
        auto m = co_await receive(xid, until, stop);
        if (!m)
          break;
        if (*m->type == message_type::offer && !m->yiaddr.is_any() &&
            (m->server_id || m->siaddr.value)) {
          ++stats_.offers;
          offer = m;
          break;
        }
        ++stats_.ignored;
      }
    }
    if (!offer)
      co_return;
    state_ = state::requesting;
    for (unsigned attempt = 0; attempt < cfg_.request_attempts && !stop.requested(); ++attempt) {
      ++stats_.requests;
      request_fields f = make_fields(message_type::request, xid);
      f.requested = offer->yiaddr;
      f.server_id = offer->server_id.value_or(offer->siaddr);
      f.hostname = cfg_.hostname;
      f.secs = secs_since(started);
      request_sent_ = timers_->now();
      co_await send(f, {io::ipv4_address::broadcast(), server_port});
      const time::instant until = timers_->now() + backoff(attempt);
      while (!stop.requested()) {
        auto m = co_await receive(xid, until, stop);
        if (!m)
          break;
        if (*m->type == message_type::ack && take_lease(*m)) {
          ++stats_.acks;
          state_ = state::probing;
          co_return;
        }
        if (*m->type == message_type::nak) {
          ++stats_.naks;
          state_ = state::init;
          co_return;
        }
      }
    }
    state_ = state::init;
  }

  // Probes the acknowledged address; declines it on conflict.
  vtr::task<void> do_probe(io::cancel_token stop) {
    host_->probe(lease_.address);
    (void)co_await timers_->sleep_until(timers_->now() + cfg_.probe_wait, stop);
    if (stop.requested())
      co_return;
    if (host_->conflict()) {
      ++stats_.declines;
      request_fields f = make_fields(message_type::decline, next_xid());
      f.requested = lease_.address;
      f.server_id = lease_.server;
      co_await send(f, {io::ipv4_address::broadcast(), server_port});
      lease_ = {};
      state_ = state::init;
      (void)co_await timers_->sleep_until(timers_->now() + cfg_.decline_wait, stop);
      co_return;
    }
    host_->bind(lease_);
    state_ = state::bound;
  }

  // BOUND -> RENEWING -> REBINDING; returns in BOUND (renewed) or INIT (lost).
  vtr::task<void> do_bound(io::cancel_token stop) {
    const time::instant t1 = lease_.obtained + lease_.t1, t2 = lease_.obtained + lease_.t2,
                        expiry = lease_.obtained + lease_.lease_time;
    (void)co_await timers_->sleep_until(t1, stop);
    if (stop.requested())
      co_return;
    const std::uint32_t xid = next_xid();
    while (!stop.requested()) {
      const time::instant now = timers_->now();
      if (now >= expiry) {
        ++stats_.expirations;
        host_->unbind();
        lease_ = {};
        state_ = state::init;
        co_return;
      }
      const bool rebinding = now >= t2;
      state_ = rebinding ? state::rebinding : state::renewing;
      ++(rebinding ? stats_.rebinds : stats_.renewals);
      request_fields f = make_fields(message_type::request, xid);
      f.ciaddr = lease_.address;
      f.broadcast = false;
      request_sent_ = now;
      co_await send(f, rebinding ? io::ipv4_endpoint{io::ipv4_address::broadcast(), server_port}
                                 : io::ipv4_endpoint{lease_.server, server_port});
      // RFC 2131 4.4.5: wait half the remaining time to T2 (or expiry), at least 60 s.
      const time::instant limit = rebinding ? expiry : t2;
      time::duration wait{(limit - now).ns / 2};
      if (wait < time::seconds(60))
        wait = std::min(time::seconds(60), limit - now);
      const time::instant until = now + wait;
      while (!stop.requested()) {
        auto m = co_await receive(xid, until, stop);
        if (!m)
          break;
        if (*m->type == message_type::ack && m->yiaddr == lease_.address && take_lease(*m)) {
          ++stats_.acks;
          host_->bind(lease_);
          state_ = state::bound;
          co_return;
        }
        if (*m->type == message_type::nak) {
          ++stats_.naks;
          host_->unbind();
          lease_ = {};
          state_ = state::init;
          co_return;
        }
      }
    }
  }

  request_fields make_fields(message_type t, std::uint32_t xid) const noexcept {
    request_fields f{};
    f.type = t;
    f.xid = xid;
    f.mac = mac_;
    return f;
  }

  std::uint16_t secs_since(time::instant start) const noexcept {
    const auto s = (timers_->now() - start).ns / 1'000'000'000;
    return static_cast<std::uint16_t>(s > 65535 ? 65535 : s);
  }

  Socket* sock_;
  Timers* timers_;
  Host* host_;
  io::mac_address mac_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  state state_ = state::init;
  lease_info lease_{};
  time::instant request_sent_{};
  client_stats stats_{};
};

} // namespace vtr::dhcp
