// DHCPv6 client (RFC 8415), generic over a datagram socket with IPv6 endpoints bound to
// port 546 and a timer service (decision 0043). Two modes, chosen by the router
// advertisements' flags (RFC 4861 4.2) that the host reports: Managed, a stateful client
// for one non-temporary address (IA_NA); Other only, an information-request client for
// DNS servers. Without either flag the client waits.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dhcp6 {

enum class message_type : std::uint8_t {
  solicit = 1,
  advertise = 2,
  request = 3,
  confirm = 4,
  renew = 5,
  rebind = 6,
  reply = 7,
  release = 8,
  decline = 9,
  reconfigure = 10,
  information_request = 11
};

// Option codes (RFC 8415 21, RFC 3646 for DNS).
namespace option {
inline constexpr std::uint16_t client_id = 1, server_id = 2, ia_na = 3, ia_addr = 5, oro = 6,
                               preference = 7, elapsed_time = 8, status_code = 13,
                               rapid_commit = 14, dns_servers = 23, information_refresh_time = 32,
                               sol_max_rt = 82, inf_max_rt = 83;
} // namespace option

enum class status : std::uint16_t {
  success = 0,
  unspec_fail = 1,
  no_addrs_avail = 2,
  no_binding = 3,
  not_on_link = 4,
  use_multicast = 5
};

inline constexpr std::uint16_t client_port = 546, server_port = 547;
// All_DHCP_Relay_Agents_and_Servers (RFC 8415 7.1).
inline constexpr io::ipv6_address all_servers =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 1, 2);
inline constexpr std::uint32_t infinity = 0xffffffffu;

// A DUID (RFC 8415 11): at most 128 octets after its 2-octet type.
inline constexpr std::size_t max_duid = 130;
struct duid {
  std::array<std::byte, max_duid> bytes{};
  std::uint8_t size = 0;
  [[nodiscard]] std::span<const std::byte> view() const noexcept { return {bytes.data(), size}; }
  [[nodiscard]] bool empty() const noexcept { return size == 0; }
  friend bool operator==(const duid& a, const duid& b) noexcept {
    return a.size == b.size && std::memcmp(a.bytes.data(), b.bytes.data(), a.size) == 0;
  }
  // DUID-LL (11.4): type 3, hardware type 1 (Ethernet), the link-layer address. For a
  // device whose link-layer address is permanent (RFC 8415 11.4 allows it in place of
  // DUID-LLT, which needs a clock that survives restarts).
  static duid from_mac(const io::mac_address& m) noexcept {
    duid d;
    store_be16(d.bytes.data(), 3);
    store_be16(d.bytes.data() + 2, 1);
    std::memcpy(d.bytes.data() + 4, m.bytes.data(), 6);
    d.size = 10;
    return d;
  }
};

inline constexpr std::size_t max_dns_servers = 3; // more are dropped

// --- codec ----------------------------------------------------------------------------------
struct message {
  message_type type{};
  std::uint32_t xid = 0; // 24 bits
  duid client_id{}, server_id{};
  std::uint8_t preference = 0;
  std::optional<status> status_code; // the message's own (not an IA's)
  // The IA_NA with the client's IAID, if any (the first; later ones are ignored).
  bool has_ia = false;
  std::uint32_t t1 = 0, t2 = 0;
  std::optional<status> ia_status;
  // Its first address with a nonzero valid lifetime no shorter than the preferred one
  // (RFC 8415 21.6) and no status other than Success.
  bool has_address = false;
  io::ipv6_address address{};
  std::uint32_t preferred = 0, valid = 0;
  // An address of the IA given a valid lifetime of 0: the server takes it back.
  bool address_withdrawn = false;
  io::ipv6_address withdrawn{};
  std::array<io::ipv6_address, max_dns_servers> dns{};
  std::uint8_t dns_count = 0;
  std::optional<std::uint32_t> refresh_time, sol_max_rt, inf_max_rt;
  bool rapid_commit = false;
};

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

// Parses a server message (Advertise, Reply, Reconfigure). The IA_NA kept is the first
// with `iaid`. nullopt if malformed: shorter than its header, an option cut short, a
// relay message, or a client message type.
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

// A client message. `server`: the Server Identifier, if one is sent. `ia`: an IA_NA with
// `iaid`, holding `address` unless it is unspecified (lifetimes 0: RFC 8415 18.2 lets the
// server choose them).
struct request_fields {
  message_type type{};
  std::uint32_t xid = 0;
  const duid* client = nullptr;
  const duid* server = nullptr;
  std::uint16_t elapsed_cs = 0; // centiseconds, saturated at 0xffff (21.9)
  bool ia = false;
  std::uint32_t iaid = 0;
  io::ipv6_address address{};
};

// The largest message build() writes.
inline constexpr std::size_t max_request_size =
    4 + 4 + max_duid + 4 + max_duid + 4 + 2 + 4 + 8 + 4 + 12 + 4 + 24;

// Builds a client message into `out` (at least max_request_size bytes); returns its size.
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

// --- client ----------------------------------------------------------------------------------
struct lease {
  io::ipv6_address address{};
  std::uint32_t preferred = 0, valid = 0, t1 = 0, t2 = 0; // seconds; `infinity`: forever
  time::instant obtained{};                               // when its Request was sent
  duid server{};
  static time::instant after(time::instant from, std::uint32_t secs) noexcept {
    return secs == infinity ? time::instant::max() : from + time::seconds(secs);
  }
  [[nodiscard]] time::instant preferred_until() const noexcept {
    return after(obtained, preferred);
  }
  [[nodiscard]] time::instant valid_until() const noexcept { return after(obtained, valid); }
};

struct other_config {
  std::array<io::ipv6_address, max_dns_servers> dns{};
  std::uint8_t dns_count = 0;
};

template <class H>
concept dhcp6_host =
    requires(H& h, const lease& l, const io::ipv6_address& a, const other_config& o) {
      { h.managed() } -> std::same_as<bool>; // the last RA's M flag
      { h.other() } -> std::same_as<bool>;   // and its O flag
      h.bind(l);                             // adds the address (again on renewal: new lifetimes)
      h.unbind(l);                           // removes it
      { h.tentative(a) } -> std::same_as<bool>; // DAD has not finished with `a` yet
      { h.duplicate(a) } -> std::same_as<bool>; // DAD found `a` in use
      h.configure(o);                           // DNS servers, from either mode
    };

struct config {
  // Keys the generator for transaction IDs and retransmission jitter (RFC 8415 15). From
  // the platform entropy source; no default, so a composition that forgets it does not
  // compile.
  random::key seed;
  std::uint32_t iaid = 1; // the same across restarts (RFC 8415 12.1)
  // How long after binding the address DAD's verdict is first read (RFC 8415 18.2.10.1
  // needs DAD before use: one solicitation and RetransTimer, 1 s, by default); while the
  // host still has it tentative (a longer RetransTimer, more transmissions), it is read
  // again every `dad_poll`.
  time::duration dad_wait = time::seconds(2);
  time::duration dad_poll = time::milliseconds(250);
  // Transmissions at most `rate_limit` per `rate_window` (RFC 8415 14.1, a token bucket,
  // its suggested 20 in 20 s); more are not sent (counted in rate_limited).
  unsigned rate_limit = 20;
  time::duration rate_window = time::seconds(20);
  // After a Decline (DAD found the address in use) or a failed Request, the wait before
  // soliciting again (as DHCPv4's 10 s, RFC 2131 3.1.5).
  time::duration failure_wait = time::seconds(10);
  bool release_on_stop = true; // RFC 8415 18.2.7
  time::duration release_linger = time::milliseconds(100);
};

enum class state : std::uint8_t {
  idle,        // no Managed or Other flag
  information, // Information-request, then waiting out the refresh time
  soliciting,
  requesting,
  checking, // waiting for DAD's verdict on the leased address
  bound,
  renewing,
  rebinding,
  confirming // the link returned (RFC 8415 18.2.12)
};

struct client_stats {
  std::uint64_t solicits = 0, advertises = 0, requests = 0, replies = 0, renews = 0, rebinds = 0,
                confirms = 0, releases = 0, declines = 0, information_requests = 0, expirations = 0,
                ignored = 0, no_binding = 0, withdrawn = 0, link_changes = 0;
  std::uint64_t receive_no_buffer = 0, receive_errors = 0, timer_failures = 0, sends_suppressed = 0;
  std::uint64_t rate_limited = 0; // transmissions over config::rate_limit, not sent
};

// `Frames`: where the client's coroutine frames come from (decision 0040), the default
// pool by default.
template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host,
          class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(std::is_same_v<typename Socket::endpoint_type, io::ipv6_endpoint>);

public:
  client(Socket& s, Timers& t, Host& h, io::mac_address mac, buffer_pool& pool, const config& c,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), host_(&h), duid_(duid::from_mac(mac)), pool_(&pool), cfg_(c),
        rng_(c.seed), frames_(frames) {}

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const lease& current_lease() const noexcept { return lease_; }
  [[nodiscard]] bool bound() const noexcept { return bound_; }
  // The timer service could not time a wait and cannot yield either: run() returned
  // rather than spin (a failure must suspend, and nothing could).
  [[nodiscard]] bool stalled() const noexcept { return stalled_; }
  [[nodiscard]] const other_config& configuration() const noexcept { return other_; }
  [[nodiscard]] const client_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const duid& client_duid() const noexcept { return duid_; }

  // The router advertisements' flags changed (net::report_router_flags): an idle or
  // information-only client looks at them again; a bound one keeps its lease.
  void mode_changed() noexcept {
    if (running_ && !bound_ && wake_)
      wake_->request_cancel();
  }

  // The composition reports link state. On return a bound client confirms its address
  // (RFC 8415 18.2.12) and an information-only one asks again.
  void link_changed(bool up) noexcept {
    ++stats_.link_changes;
    if (!up || !running_)
      return;
    link_returned_ = true;
    if (wake_)
      wake_->request_cancel();
  }

  // Runs the client until `stop` is canceled; then releases the lease (if configured) and
  // removes the address.
  vtr::task<void> run(io::cancel_token stop) {
    running_ = true;
    state_frames frames(frames_.get());
    while (!stop.requested() && !stalled_) {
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

private:
  using state_frames = vtr::alloc::single_instance_over<Frames>;

  // Retransmission parameters (RFC 8415 15, the constants of 7.6).
  struct retrans {
    time::duration irt, mrt;
    unsigned mrc = 0;                         // transmissions; 0: no limit
    time::instant end = time::instant::max(); // MRD as an instant
    bool collect = false; // Solicit: gather Advertises for the first RT (18.2.1)
  };

  std::uint32_t next_xid() noexcept { return rng_.next32() & 0xffffffu; }
  // RT scaled by 1 + RAND, RAND uniform in [-0.1, 0.1]; in (0, 0.1] when `positive`
  // (the first Solicit's RT must exceed IRT, 18.2.1).
  time::duration jitter(time::duration rt, bool positive = false) noexcept {
    const std::int64_t r = positive ? rng_.between(1, 100) : rng_.between(-100, 100);
    return time::duration{rt.ns + rt.ns / 1000 * r};
  }
  time::duration random_below(time::duration d) noexcept {
    return time::microseconds(rng_.between(0, d.ns / 1000));
  }

  request_fields fields(message_type t, std::uint32_t xid) const noexcept {
    request_fields f;
    f.type = t;
    f.xid = xid;
    f.client = &duid_;
    f.iaid = cfg_.iaid;
    return f;
  }

  // RFC 8415 14.1's token bucket: `rate_limit` tokens, refilled over `rate_window`; a
  // transmission takes one. It starts full.
  bool take_token() noexcept {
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

  vtr::task<bool> send(const request_fields& f) {
    if (untimed_) { // as dhcp::client: the last wait was not timed, so do not flood
      ++stats_.sends_suppressed;
      co_return false;
    }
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

  // A server message answering `xid` of type `want`, until `until`; nullopt on timeout,
  // stop or failure (a failure waits out the attempt, as dhcp::client does).
  vtr::task<std::optional<message>> receive(std::uint32_t xid, message_type want,
                                            time::instant until, io::cancel_token stop) {
    while (!stop.requested() && !stalled_ && timers_->now() < until) {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      if (!dl.active()) {
        // A deadline that could not be armed is a failure of the attempt (not a receive
        // without a time limit): waited out like the others.
        ++stats_.timer_failures;
        co_await wait_out(until, stop, true);
        co_return std::nullopt;
      }
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        ++stats_.receive_no_buffer;
        co_await wait_out(until, stop, true);
        co_return std::nullopt;
      }
      auto c = co_await sock_->receive_from(std::move(l), src.token());
      if (!c.status) {
        if (c.status.error() != io::error::canceled) {
          ++stats_.receive_errors;
          co_await wait_out(until, stop, true);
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

  vtr::task<void> wait_out(time::instant until, io::cancel_token stop, bool after_failure = false) {
    const bool timed = co_await io::pause_until(*timers_, until, stop);
    if (!timed) {
      ++stats_.timer_failures;
      // pause_until yielded if the service can: other work runs and may free a timer. One
      // that cannot yield gave no suspension at all, and every loop here would spin on the
      // core: the client stops instead (stalled()).
      if constexpr (!requires(Timers& t) { t.yield(); })
        stalled_ = true;
    }
    untimed_ = after_failure && !timed;
  }

  // One exchange (RFC 8415 15): `f` sent and retransmitted per `r` until a message of type
  // `want` answers it. For a Solicit, the best Advertise of the first RT, or else the first
  // after it (18.2.1); an Advertise without an address is ignored (16.3).
  vtr::task<std::optional<message>> transact(request_fields f, message_type want, retrans r,
                                             io::cancel_token stop) {
    const time::instant started = timers_->now();
    std::optional<message> best;
    time::duration rt = jitter(r.irt, r.collect);
    for (unsigned sent = 0; !stop.requested() && !stalled_; ++sent) {
      const time::instant now = timers_->now();
      if ((r.mrc != 0 && sent >= r.mrc) || now >= r.end)
        co_return std::nullopt;
      const std::int64_t cs = (now - started).ns / 10'000'000;
      f.elapsed_cs = static_cast<std::uint16_t>(std::min<std::int64_t>(cs, 0xffff));
      co_await send(f);
      const time::instant until = std::min(r.end, now + rt);
      while (!stop.requested() && !stalled_) {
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

  void unbind() noexcept {
    if (bound_)
      host_->unbind(lease_);
    bound_ = false;
    lease_ = {};
  }

  // Takes the Reply's address as the lease (T1 and T2 0: 0.5 and 0.8 of the preferred
  // lifetime, RFC 8415 21.4's recommendation). False if the Reply has no address for us.
  bool take_lease(const message& m, time::instant sent) noexcept {
    if (!m.has_address || m.address.is_any() || m.address.is_multicast() ||
        m.address.is_link_local())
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
  void take_other(const message& m) noexcept {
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

  // Solicit -> Request -> DAD; ends bound, or back where it started after a failure wait.
  vtr::task<void> do_acquire(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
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
    while (!stop.requested() && !stalled_ && host_->tentative(lease_.address))
      co_await wait_out(timers_->now() + cfg_.dad_poll, stop);
    if (stop.requested() || stalled_)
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

  // Request (18.2.2: REQ_TIMEOUT 1 s, REQ_MAX_RT 30 s, REQ_MAX_RC 10) for `addr` from
  // `server`; binds the address the Reply gives.
  vtr::task<bool> request(duid server, io::ipv6_address addr, io::cancel_token stop) {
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

  // Renew at T1, Rebind at T2, the address removed at the end of its valid lifetime.
  vtr::task<void> do_bound(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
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

  // A Renew or Rebind until `end`. True if the lease was renewed (or replaced); false if
  // no answer came, or the binding was lost (then the address is removed).
  vtr::task<bool> refresh(message_type t, time::instant end, io::cancel_token stop) {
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

  vtr::task<bool> take_refresh(const message& m, message_type t, time::instant sent,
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

  // The link came back (18.2.12): Confirm (CNF_MAX_DELAY 1 s, CNF_TIMEOUT 1 s, CNF_MAX_RT
  // 4 s, CNF_MAX_RD 10 s). NotOnLink removes the address; no answer keeps it (18.2.3).
  vtr::task<void> do_confirm(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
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

  // Information-request (18.2.6: INF_MAX_DELAY 1 s, INF_TIMEOUT 1 s, INF_MAX_RT), then the
  // refresh time (21.23: 86400 s by default, at least 600 s).
  vtr::task<void> do_information(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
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

  Socket* sock_;
  Timers* timers_;
  Host* host_;
  duid duid_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* wake_ = nullptr;
  time::duration sol_max_rt_ = time::seconds(3600), inf_max_rt_ = time::seconds(3600);
  bool running_ = false, bound_ = false, link_returned_ = false, untimed_ = false;
  bool stalled_ = false, bucket_started_ = false;
  std::int64_t bucket_ns_ = 0; // the token bucket's content (take_token)
  time::instant bucket_at_{};
  state state_ = state::idle;
  lease lease_{};
  other_config other_{};
  client_stats stats_{};
};

} // namespace vtr::dhcp6
