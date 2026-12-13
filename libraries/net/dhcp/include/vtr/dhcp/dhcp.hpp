// DHCPv4 client (RFC 2131, options RFC 2132), generic over a datagram socket bound to port
// 68 and a timer service. The host (interface) is reached through the `dhcp_host` concept:
// it applies and removes the lease and probes the offered address for conflicts (RFC 5227
// as required by RFC 2131 section 2.2).
#pragma once

#include <algorithm>
#include <array>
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

// A classless static route (option 121, RFC 3442): `prefix_length` leading bits of
// `destination`, reached through `router` (any(): on the link).
struct static_route {
  io::ipv4_address destination{};
  std::uint8_t prefix_length = 0;
  io::ipv4_address router{};
  friend bool operator==(const static_route&, const static_route&) = default;
};
// Routes kept from one option 121, the most specific; the others are dropped and counted
// (`message::routes_dropped`, `lease_info::routes_dropped`). The default route (prefix 0)
// is kept apart, as the lease's router, and does not count.
inline constexpr std::size_t max_static_routes = 4;

struct lease_info {
  io::ipv4_address address{};
  std::uint8_t prefix_length = 0;
  // Option 121's default route if it has one, else option 3's first router (RFC 3442: a
  // client that receives option 121 ignores option 3).
  io::ipv4_address router{};
  io::ipv4_address dns{};
  io::ipv4_address server{};
  std::uint16_t mtu = 0; // option 26, interface MTU; 0: not given
  std::uint8_t route_count = 0;
  std::uint16_t routes_dropped = 0; // option 121 routes past max_static_routes
  std::array<static_route, max_static_routes> routes{};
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
  std::optional<std::uint16_t> mtu; // option 26, at least 68 (RFC 2132 5.1)
  // Option 121 (RFC 3442), if present and well formed: its routes but the default, up to
  // max_static_routes, the most specific kept (the others counted in routes_dropped), and
  // the default route's router.
  bool has_static_routes = false;
  std::uint8_t route_count = 0;
  std::uint16_t routes_dropped = 0; // an option 121 over 255 bytes (RFC 3396) holds more
  std::array<static_route, max_static_routes> routes{};
  std::optional<io::ipv4_address> default_route;
};

inline std::uint8_t prefix_from_mask(io::ipv4_address m) noexcept {
  std::uint8_t n = 0;
  for (std::uint32_t v = m.value; v & 0x80000000u; v <<= 1)
    ++n;
  return n;
}

namespace detail {
// True if `d` is a well-formed option area: every option complete, up to an end option (255)
// or the area's end.
inline bool well_formed(std::span<const std::byte> d) noexcept {
  for (std::size_t i = 0; i < d.size();) {
    const auto code = std::to_integer<std::uint8_t>(d[i]);
    if (code == 255)
      return true;
    if (code == 0) {
      ++i;
      continue;
    }
    if (i + 1 >= d.size() || i + 2 + std::to_integer<std::size_t>(d[i + 1]) > d.size())
      return false;
    i += 2 + std::to_integer<std::size_t>(d[i + 1]);
  }
  return true;
}

// The option areas of a message in the order options are read (RFC 2131 4.1: the options
// field, then `file`, then `sname`), each well formed.
struct option_areas {
  std::array<std::span<const std::byte>, 3> area{};
  std::size_t count = 0;
};

// One option's value: the concatenation of every instance of its code, across the areas in
// order (RFC 3396 section 7: a long option is split into several instances, which the
// receiver joins). Reads it as one byte stream.
class option_reader {
public:
  option_reader(const option_areas& a, std::uint8_t code) noexcept : a_(&a), code_(code) {
    for (std::size_t k = 0; k < a.count; ++k) {
      std::size_t i = 0;
      std::span<const std::byte> v;
      while (find(a.area[k], i, v)) {
        size_ += v.size();
        present_ = true;
      }
    }
  }
  [[nodiscard]] bool present() const noexcept { return present_; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The next `out.size()` bytes of the value; false (and `out` unspecified) past its end.
  bool read(std::span<std::byte> out) noexcept {
    for (std::size_t n = 0; n < out.size();) {
      while (cur_.empty()) {
        if (area_ >= a_->count)
          return false;
        if (!find(a_->area[area_], pos_, cur_)) {
          ++area_;
          pos_ = 0;
        }
      }
      const std::size_t take = std::min(out.size() - n, cur_.size());
      std::memcpy(out.data() + n, cur_.data(), take);
      cur_ = cur_.subspan(take);
      n += take;
    }
    return true;
  }

private:
  // The next instance of `code_` in `d` at or after `i` (in `v`); `i` moves past it.
  bool find(std::span<const std::byte> d, std::size_t& i,
            std::span<const std::byte>& v) const noexcept {
    while (i < d.size()) {
      const auto code = std::to_integer<std::uint8_t>(d[i]);
      if (code == 255)
        break;
      if (code == 0) {
        ++i;
        continue;
      }
      const std::size_t len = std::to_integer<std::size_t>(d[i + 1]);
      const std::size_t at = i + 2;
      i = at + len;
      if (code == code_) {
        v = d.subspan(at, len);
        return true;
      }
    }
    i = d.size();
    return false;
  }

  const option_areas* a_;
  std::uint8_t code_;
  bool present_ = false;
  std::size_t size_ = 0;
  std::size_t area_ = 0, pos_ = 0;
  std::span<const std::byte> cur_{};
};

// A fixed-size option: present with exactly `N` bytes or, for a `list`, at least `N` bytes
// of which the first `N` are read.
template <std::size_t N>
inline bool read_fixed(const option_areas& a, std::uint8_t code, std::array<std::byte, N>& out,
                       bool list = false) noexcept {
  option_reader r(a, code);
  if (!r.present() || (list ? r.size() < N : r.size() != N))
    return false;
  return r.read(out);
}

// Option 121 (RFC 3442 section 3): routes as (width, significant destination octets,
// router). The whole option is ignored if malformed (a width over 32, a route cut short),
// or if a destination has bits set past its width.
inline void parse_static_routes(const option_areas& a, message& m) noexcept {
  option_reader r(a, 121);
  if (!r.present() || r.size() < 5)
    return;
  message out = m;
  out.route_count = 0;
  out.routes_dropped = 0;
  out.default_route.reset();
  for (std::size_t left = r.size(); left > 0;) {
    std::array<std::byte, 1> w;
    if (!r.read(w))
      return;
    const auto width = std::to_integer<std::uint8_t>(w[0]);
    if (width > 32)
      return;
    const std::size_t octets = (width + 7u) / 8u;
    if (left < 1 + octets + 4)
      return;
    std::array<std::byte, 8> v{};
    if (!r.read(std::span(v).first(octets + 4)))
      return;
    left -= 1 + octets + 4;
    std::array<std::byte, 4> dst{};
    std::memcpy(dst.data(), v.data(), octets);
    const std::uint32_t d = load_be32(dst.data());
    const std::uint32_t mask = width == 0 ? 0 : ~std::uint32_t{0} << (32 - width);
    if ((d & ~mask) != 0)
      return;
    const io::ipv4_address router{load_be32(v.data() + octets)};
    if (width == 0) {
      if (!out.default_route)
        out.default_route = router;
    } else if (out.route_count < max_static_routes) {
      out.routes[out.route_count++] = {io::ipv4_address{d}, width, router};
    } else {
      // Full: the least specific route gives way to a more specific one, so a dropped
      // route's traffic follows a wider one (or the default) rather than a /32 being lost
      // for its place in the option (review P9A-14).
      static_route* widest = &out.routes[0];
      for (auto& kept : out.routes)
        if (kept.prefix_length < widest->prefix_length)
          widest = &kept;
      if (widest->prefix_length < width)
        *widest = {io::ipv4_address{d}, width, router};
      if (out.routes_dropped < 0xffff)
        ++out.routes_dropped;
    }
  }
  out.has_static_routes = true;
  m = out;
}
} // namespace detail

inline constexpr std::size_t sname_offset = 44, sname_size = 64;
inline constexpr std::size_t file_offset = 108, file_size = 128;

// Parses a BOOTREPLY. Option overload (52, RFC 2132 9.3) is honored: options continue in
// the `file` field (1), the `sname` field (2) or both (3), read in that order (RFC 2131
// 4.1). An option given in several instances, in one area or across them, is the
// concatenation of their values (RFC 3396).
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
  detail::option_areas a;
  a.area[a.count++] = d.subspan(fixed_size + 4);
  if (!detail::well_formed(a.area[0]))
    return std::nullopt;
  // Only the options field may carry the overload option (RFC 2132 9.3).
  std::uint8_t overload = 0;
  if (std::array<std::byte, 1> v; detail::read_fixed(a, 52, v))
    overload = std::to_integer<std::uint8_t>(v[0]);
  if (overload > 3)
    return std::nullopt;
  if (overload & 1)
    a.area[a.count++] = d.subspan(file_offset, file_size);
  if (overload & 2)
    a.area[a.count++] = d.subspan(sname_offset, sname_size);
  for (std::size_t k = 1; k < a.count; ++k)
    if (!detail::well_formed(a.area[k]))
      return std::nullopt;
  auto addr = [&](std::uint8_t code, bool list = false) -> std::optional<io::ipv4_address> {
    if (std::array<std::byte, 4> v; detail::read_fixed(a, code, v, list))
      return io::ipv4_address{load_be32(v.data())};
    return std::nullopt;
  };
  auto u32 = [&](std::uint8_t code) -> std::optional<std::uint32_t> {
    if (std::array<std::byte, 4> v; detail::read_fixed(a, code, v))
      return load_be32(v.data());
    return std::nullopt;
  };
  if (std::array<std::byte, 1> v; detail::read_fixed(a, 53, v))
    m.type = static_cast<message_type>(std::to_integer<std::uint8_t>(v[0]));
  m.server_id = addr(54);
  m.subnet_mask = addr(1);
  m.router = addr(3, true);
  m.dns = addr(6, true);
  m.requested = addr(50);
  m.lease_seconds = u32(51);
  m.t1_seconds = u32(58);
  m.t2_seconds = u32(59);
  if (std::array<std::byte, 2> v; detail::read_fixed(a, 26, v) && load_be16(v.data()) >= 68)
    m.mtu = load_be16(v.data());
  detail::parse_static_routes(a, m);
  return m;
}

// The fields of a client message, for `build`.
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

// Builds a client message into `out` (at least 548 bytes); returns its size.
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
    // 121 before 3, as RFC 3442 section 4 asks (for servers that answer in request order).
    const std::byte prl[] = {std::byte{1},  std::byte{121}, std::byte{3},  std::byte{6},
                             std::byte{26}, std::byte{51},  std::byte{58}, std::byte{59}};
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
    // RFC 3442: with option 121, option 3 is ignored; the default route, if any, is the router.
    if (m.has_static_routes) {
      l.router = m.default_route.value_or(io::ipv4_address{});
      l.route_count = m.route_count;
      l.routes_dropped = m.routes_dropped;
      l.routes = m.routes;
    } else {
      l.router = m.router.value_or(io::ipv4_address{});
    }
    l.mtu = m.mtu.value_or(0);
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

  // The one frame block the state coroutines below take turns in (decision 0040).
  using state_frames = vtr::alloc::single_instance_over<Frames>;

  // INIT -> SELECTING -> REQUESTING; ends in PROBING (ACK) or back in INIT.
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
