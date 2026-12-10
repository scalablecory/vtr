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
#include <type_traits>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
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

namespace detail {
// Parses one option area into `m`. `overload`, if non-null, receives option 52 (only the
// options field may carry it). False if the area is malformed.
inline bool parse_options(std::span<const std::byte> d, message& m,
                          std::uint8_t* overload) noexcept {
  auto addr = [](std::span<const std::byte> v) { return io::ipv4_address{load_be32(v.data())}; };
  for (std::size_t i = 0; i < d.size();) {
    const auto code = std::to_integer<std::uint8_t>(d[i]);
    if (code == 255)
      break;
    if (code == 0) {
      ++i;
      continue;
    }
    if (i + 1 >= d.size())
      return false;
    const std::size_t len = std::to_integer<std::size_t>(d[i + 1]);
    if (i + 2 + len > d.size())
      return false;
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
      if (len == 1 && overload)
        *overload = std::to_integer<std::uint8_t>(v[0]);
      break;
    default:
      break;
    }
    i += 2 + len;
  }
  return true;
}
} // namespace detail

inline constexpr std::size_t sname_offset = 44, sname_size = 64;
inline constexpr std::size_t file_offset = 108, file_size = 128;

// Parses a BOOTREPLY. Option overload (52, RFC 2132 9.3) is honored: options continue in
// the `file` field (1), the `sname` field (2) or both (3), read in that order (RFC 2131
// 4.1). An option split across areas is not concatenated (RFC 3396 is not supported).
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
  std::uint8_t overload = 0;
  if (!detail::parse_options(d.subspan(fixed_size + 4), m, &overload))
    return std::nullopt;
  if (overload > 3)
    return std::nullopt;
  if ((overload & 1) && !detail::parse_options(d.subspan(file_offset, file_size), m, nullptr))
    return std::nullopt;
  if ((overload & 2) && !detail::parse_options(d.subspan(sname_offset, sname_size), m, nullptr))
    return std::nullopt;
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
  if (f.hostname && *f.hostname) { // option 12: at least one octet, no NUL (RFC 2132 3.14)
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
  h.probe(a);                             // one ARP probe of a series (RFC 5227 2.1.1)
  { h.conflict() } -> std::same_as<bool>; // anyone claimed `a` since the series began
  h.probe_done();                         // ends the series
};

// What survives a restart: enough for INIT-REBOOT (RFC 2131 3.2), which asks the server to
// confirm the address. Lease times are not kept (the clock restarts).
struct stored_lease {
  io::ipv4_address address{};
  io::ipv4_address server{};
};

// Lease storage a composition may supply (the TAP build keeps it in a file). Without one
// (`no_lease_store`, the default) the client always starts in INIT and the code for loading
// and saving is not instantiated.
template <class S>
concept lease_store = requires(S& s, const stored_lease& l) {
  { s.load() } -> std::same_as<std::optional<stored_lease>>;
  s.save(l);
  s.clear();
};

struct no_lease_store {
  std::optional<stored_lease> load() noexcept { return std::nullopt; }
  void save(const stored_lease&) noexcept {}
  void clear() noexcept {}
};

struct config {
  // Keys the client's generator for transaction IDs (RFC 2131 4.1: "random") and
  // retransmission jitter. From the platform entropy source; no default, so a composition
  // that forgets it does not compile.
  random::key seed;
  const char* hostname = nullptr;
  // A random wait of up to this long before the first DISCOVER, so machines booted
  // together do not all ask at once (RFC 2131 4.4.1 asks for 1 to 10 s). Zero by default
  // for the boot-to-ready target; a deployment that boots many machines together sets it.
  time::duration initial_delay_max = time::duration::zero();
  time::duration initial_retransmit = time::seconds(4); // RFC 2131 4.1
  time::duration max_retransmit = time::seconds(64);
  unsigned request_attempts = 4;
  // Address conflict detection before using an offered address (RFC 5227 2.1.1 and its
  // constants): a random wait up to `probe_wait`, `probe_num` probes `probe_min` to
  // `probe_max` apart, then `announce_wait` for late answers.
  time::duration probe_wait = time::seconds(1);
  unsigned probe_num = 3;
  time::duration probe_min = time::seconds(1);
  time::duration probe_max = time::seconds(2);
  time::duration announce_wait = time::seconds(2);
  time::duration decline_wait = time::seconds(10); // RFC 2131 3.1.5
  // After `max_conflicts` conflicts, at most one attempt per `rate_limit_interval`
  // (RFC 5227 MAX_CONFLICTS, RATE_LIMIT_INTERVAL).
  unsigned max_conflicts = 10;
  time::duration rate_limit_interval = time::seconds(60);
  // Send DHCPRELEASE when stopped while holding a lease (RFC 2131 4.4.6).
  bool release_on_stop = true;
  // How long the address stays configured after the RELEASE is sent, so resolving the
  // server's link address (which needs our address) can finish.
  time::duration release_linger = time::milliseconds(100);
};

enum class state : std::uint8_t {
  init,
  selecting,
  requesting,
  probing,
  bound,
  renewing,
  rebinding,
  rebooting // INIT-REBOOT/REBOOTING: confirming a known address (RFC 2131 3.2)
};

struct client_stats {
  std::uint64_t discovers = 0, requests = 0, offers = 0, acks = 0, naks = 0, declines = 0,
                renewals = 0, rebinds = 0, expirations = 0, ignored = 0, reboots = 0, releases = 0,
                link_changes = 0, addresses_lost = 0;
  std::uint64_t receive_no_buffer = 0; // a receive found the pool empty
  std::uint64_t receive_errors = 0;    // a receive failed (not by timeout or stop)
  std::uint64_t timer_failures = 0;    // a deadline or wait that could not be armed
  std::uint64_t sends_suppressed = 0;  // not sent: the wait before could not be timed
};

// `Frames`: where the client's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the client.
template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host,
          lease_store Store = no_lease_store, class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  client(Socket& s, Timers& t, Host& h, io::mac_address mac, buffer_pool& pool, const config& c,
         Store store = {}, Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), host_(&h), mac_(mac), pool_(&pool), cfg_(c), rng_(c.seed),
        store_(std::move(store)), frames_(frames) {}

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const lease_info& lease() const noexcept { return lease_; }
  [[nodiscard]] const client_stats& stats() const noexcept { return stats_; }

  // The composition reports link state (carrier). Losing the link keeps the lease; getting
  // it back confirms the lease with INIT-REBOOT (RFC 2131 3.2: the client may have moved
  // to another network) or, without one, restarts discovery at once.
  void link_changed(bool up) noexcept {
    ++stats_.link_changes;
    if (!up || !running_)
      return;
    link_returned_ = true;
    if (wake_)
      wake_->request_cancel();
  }

  // The interface lost its address to another host (RFC 5227 2.4): the lease is dropped and
  // discovery starts again. The stack calls this through its address-lost hook.
  void address_lost() noexcept {
    if (!running_ || !bound_)
      return;
    address_lost_ = true;
    if (wake_)
      wake_->request_cancel();
  }

  // Runs the client until `stop` is canceled; then releases the lease (if configured) and
  // unconfigures the interface.
  vtr::task<void> run(io::cancel_token stop) {
    running_ = true;
    if constexpr (!std::is_same_v<Store, no_lease_store>) {
      if (auto s = store_.load(); s && !s->address.is_any()) {
        lease_ = {};
        lease_.address = s->address;
        lease_.server = s->server;
        state_ = state::rebooting;
      }
    }
    if (state_ == state::init && cfg_.initial_delay_max > time::duration::zero())
      co_await wait_out(
          timers_->now() + random_between(time::duration::zero(), cfg_.initial_delay_max), stop);
    // One block for every state's frame (decision 0040): it grows to the largest state's
    // frame once, then serves each state the client enters for as long as it runs.
    state_frames frames(frames_.get());
    while (!stop.requested()) {
      io::linked_cancel_source phase(stop);
      wake_ = &phase.source();
      const io::cancel_token t = phase.token();
      switch (state_) {
      case state::init:
        co_await do_init(std::allocator_arg, frames, t);
        break;
      case state::probing:
        co_await do_probe(std::allocator_arg, frames, t);
        break;
      case state::bound:
        co_await do_bound(std::allocator_arg, frames, t);
        break;
      case state::rebooting:
        co_await do_reboot(std::allocator_arg, frames, t);
        break;
      default:
        state_ = state::init;
        break;
      }
      wake_ = nullptr;
      if (address_lost_ && !stop.requested()) {
        address_lost_ = false;
        link_returned_ = false;
        ++stats_.addresses_lost;
        lose_lease();
        continue;
      }
      if (link_returned_ && !stop.requested()) {
        link_returned_ = false;
        state_ = bound_ ? state::rebooting : state::init;
      }
    }
    running_ = false;
    if (bound_) {
      if (cfg_.release_on_stop) {
        ++stats_.releases;
        request_fields f = make_fields(message_type::release, next_xid());
        f.ciaddr = lease_.address;
        f.server_id = lease_.server;
        f.broadcast = false;
        co_await send(f, {lease_.server, server_port});
        (void)co_await timers_->sleep_until(timers_->now() + cfg_.release_linger);
        store_.clear();
      }
      unbind();
    }
  }

private:
  void bind() noexcept {
    host_->bind(lease_);
    bound_ = true;
    store_.save({lease_.address, lease_.server});
  }
  void unbind() noexcept {
    if (bound_)
      host_->unbind();
    bound_ = false;
  }
  void lose_lease() noexcept {
    unbind();
    store_.clear();
    lease_ = {};
    state_ = state::init;
  }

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
    // The last wait could not be timed (a failure with the timer heap full), so the
    // retry loop runs as fast as the executor yields: sending now would broadcast at that
    // rate. Nothing is sent until a wait is timed again.
    if (untimed_) {
      ++stats_.sends_suppressed;
      co_return false;
    }
    vtr::lease l = pool_->try_acquire();
    if (l.empty())
      co_return false;
    const std::size_t n = build(l.spare(), f);
    l.commit(static_cast<std::uint32_t>(n));
    auto r = co_await sock_->send_to(std::move(l), to);
    co_return r.status.has_value();
  }

  // Receives a reply matching xid, until `until`. nullopt on timeout or stop. A failure (no
  // buffer, a socket error) is not a timeout: the client waits out the attempt's time, so
  // its retransmissions keep their backoff instead of spinning on the failure.
  vtr::task<std::optional<message>> receive(std::uint32_t xid, time::instant until,
                                            io::cancel_token stop) {
    while (!stop.requested() && timers_->now() < until) {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      // Without its deadline the receive waits for the next packet (or stop, or a link
      // change): degraded, but suspended. Retrying instead would broadcast DISCOVERs as
      // fast as the loop runs.
      if (!dl.active())
        ++stats_.timer_failures;
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        ++stats_.receive_no_buffer;
        co_await wait_out(until, stop, true);
        co_return std::nullopt;
      }
      auto c = co_await sock_->receive_from(std::move(l), src.token());
      if (!c.status) {
        if (c.status.error() != io::error::canceled) { // not the deadline or stop
          ++stats_.receive_errors;
          co_await wait_out(until, stop, true);
        }
        co_return std::nullopt;
      }
      auto m = parse(c.buffer.bytes());
      if (m && m->op == 2 && m->xid == xid && m->chaddr == mac_ && m->type)
        co_return m;
      ++stats_.ignored;
    }
    co_return std::nullopt;
  }

  // `after_failure`: the wait follows a failed receive, the case that loops when it cannot
  // be timed (see send()).
  vtr::task<void> wait_out(time::instant until, io::cancel_token stop, bool after_failure = false) {
    const bool timed = co_await io::pause_until(*timers_, until, stop);
    if (!timed)
      ++stats_.timer_failures;
    untimed_ = after_failure && !timed;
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
    // Defaults 0.5 and 0.875 of the lease, each with a random fuzz of up to 1/32 of the
    // lease so that clients leased together do not renew together (RFC 2131 4.4.5).
    const std::int64_t fuzz = l.lease_time.ns / 32 / 1000; // microseconds
    const time::duration t1 =
        time::duration{l.lease_time.ns / 2} + time::microseconds(rng_.between(-fuzz, fuzz));
    const time::duration t2 =
        time::duration{l.lease_time.ns / 8 * 7} + time::microseconds(rng_.between(-fuzz, fuzz));
    l.t1 = m.t1_seconds ? time::seconds(*m.t1_seconds) : t1;
    l.t2 = m.t2_seconds ? time::seconds(*m.t2_seconds) : t2;
    // T1 < T2 < lease time (MUST); inconsistent server values get the defaults.
    if (!(l.t1 < l.t2 && l.t2 < l.lease_time)) {
      l.t1 = t1;
      l.t2 = t2;
    }
    l.obtained = request_sent_;
    if (l.address.is_any() || l.address.is_multicast() || l.address.is_broadcast())
      return false;
    lease_ = l;
    return true;
  }

  // INIT -> SELECTING -> REQUESTING; ends in PROBING (ACK) or back in INIT.
  using state_frames = vtr::alloc::single_instance_over<Frames>;

  vtr::task<void> do_init(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
    state_ = state::selecting;
    const std::uint32_t xid = next_xid();
    const time::instant started = timers_->now();
    std::optional<message> offer;
    std::uint16_t secs = 0; // of the DISCOVER that drew the offer (RFC 2131 3.1)
    for (unsigned attempt = 0; !offer && !stop.requested(); ++attempt) {
      ++stats_.discovers;
      request_fields f = make_fields(message_type::discover, xid);
      f.hostname = cfg_.hostname;
      f.secs = secs = secs_since(started);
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
      f.secs = secs; // the DISCOVER's value, so relays forward it alike (RFC 2131 3.1)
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

  // Probes the acknowledged address (RFC 5227 2.1.1); declines it on conflict.
  vtr::task<void> do_probe(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
    bool conflict = false;
    time::duration wait = random_between(time::duration{}, cfg_.probe_wait);
    for (unsigned i = 0; i < cfg_.probe_num && !conflict; ++i) {
      co_await wait_out(timers_->now() + wait, stop);
      if (stop.requested()) {
        host_->probe_done();
        co_return;
      }
      conflict = host_->conflict();
      if (!conflict)
        host_->probe(lease_.address);
      wait = i + 1 < cfg_.probe_num ? random_between(cfg_.probe_min, cfg_.probe_max)
                                    : cfg_.announce_wait;
    }
    if (!conflict) {
      co_await wait_out(timers_->now() + wait, stop);
      if (stop.requested()) {
        host_->probe_done();
        co_return;
      }
      conflict = host_->conflict();
    }
    host_->probe_done();
    if (conflict) {
      ++stats_.declines;
      ++conflicts_;
      request_fields f = make_fields(message_type::decline, next_xid());
      f.requested = lease_.address;
      f.server_id = lease_.server;
      co_await send(f, {io::ipv4_address::broadcast(), server_port});
      lease_ = {};
      state_ = state::init;
      const time::duration pause =
          conflicts_ >= cfg_.max_conflicts ? cfg_.rate_limit_interval : cfg_.decline_wait;
      co_await wait_out(timers_->now() + pause, stop);
      co_return;
    }
    conflicts_ = 0; // MAX_CONFLICTS counts conflicts since the last address that held
    bind();
    state_ = state::bound;
  }
  time::duration random_between(time::duration lo, time::duration hi) noexcept {
    if (hi <= lo)
      return lo;
    return lo + time::microseconds(rng_.between(0, (hi - lo).ns / 1000));
  }

  // INIT-REBOOT and REBOOTING (RFC 2131 3.2, 4.3.2): REQUEST the known address with no
  // server identifier and no ciaddr. ACK confirms it, NAK sends us to INIT. With no answer,
  // a lease that is still running (link return) is kept (3.2 allows it); one loaded from
  // storage, whose times are unknown, is dropped.
  vtr::task<void> do_reboot(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
    ++stats_.reboots;
    const std::uint32_t xid = next_xid();
    const time::instant started = timers_->now();
    const io::ipv4_address known = lease_.address;
    for (unsigned attempt = 0; attempt < cfg_.request_attempts && !stop.requested(); ++attempt) {
      ++stats_.requests;
      request_fields f = make_fields(message_type::request, xid);
      f.requested = known;
      f.hostname = cfg_.hostname;
      f.secs = secs_since(started);
      request_sent_ = timers_->now();
      co_await send(f, {io::ipv4_address::broadcast(), server_port});
      const time::instant until = timers_->now() + backoff(attempt);
      while (!stop.requested()) {
        auto m = co_await receive(xid, until, stop);
        if (!m)
          break;
        if (*m->type == message_type::ack && m->yiaddr == known && take_lease(*m)) {
          ++stats_.acks;
          if (bound_) {
            bind(); // same address, new times
            state_ = state::bound;
          } else {
            state_ = state::probing;
          }
          co_return;
        }
        if (*m->type == message_type::nak) {
          ++stats_.naks;
          lose_lease();
          co_return;
        }
      }
    }
    if (stop.requested())
      co_return;
    if (bound_ && timers_->now() < lease_.obtained + lease_.lease_time) {
      state_ = state::bound;
      co_return;
    }
    lose_lease();
  }

  // BOUND -> RENEWING -> REBINDING; returns in BOUND (renewed) or INIT (lost).
  vtr::task<void> do_bound(std::allocator_arg_t, state_frames&, io::cancel_token stop) {
    const time::instant t1 = lease_.obtained + lease_.t1, t2 = lease_.obtained + lease_.t2,
                        expiry = lease_.obtained + lease_.lease_time;
    co_await wait_out(t1, stop);
    if (stop.requested())
      co_return;
    const std::uint32_t xid = next_xid();
    while (!stop.requested()) {
      const time::instant now = timers_->now();
      if (now >= expiry) {
        ++stats_.expirations;
        lose_lease();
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
          bind();
          state_ = state::bound;
          co_return;
        }
        if (*m->type == message_type::nak) {
          ++stats_.naks;
          lose_lease();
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
    // The stack accepts unicast before it has an address, so the BROADCAST bit stays clear
    // (RFC 2131 4.1).
    f.broadcast = false;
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
  [[no_unique_address]] Store store_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* wake_ = nullptr; // the running phase's source, canceled on link return
  bool address_lost_ = false;
  unsigned conflicts_ = 0; // address conflicts so far (RFC 5227 MAX_CONFLICTS)
  bool running_ = false, bound_ = false, link_returned_ = false;
  bool untimed_ = false; // the last wait_out could not be timed: send nothing (see send)
  state state_ = state::init;
  lease_info lease_{};
  time::instant request_sent_{};
  client_stats stats_{};
};

} // namespace vtr::dhcp
