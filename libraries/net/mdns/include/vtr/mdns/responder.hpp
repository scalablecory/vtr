// mDNS responder (RFC 6762) for one host name's address records and, optionally, DNS-SD
// service instances (RFC 6763), generic over a datagram socket bound to port 5353 and a
// timer service (decision 0044). Over an IPv4 socket joined to 224.0.0.251 it owns the
// name's A record; over a dual-stack IPv6 socket joined to ff02::fb and 224.0.0.251 (as a
// mapped address) it also owns an AAAA record for each of the interface's usable IPv6
// addresses (up to max_ipv6_addresses). Probes the name after a random delay (8.1), defers
// on a lost simultaneous-probe tie-break (8.2), renames when a response defends the name
// (name-2, name-3, ...), announces, and answers multicast, QU and legacy unicast queries
// with known-answer suppression and multicast rate limiting. An answer for one address
// family carries the other's records as additional data (6.2). Queries for other types of
// our names get an NSEC record (6.1). A conflicting response after probing sends the names
// back to probing (9). Records leave caches with goodbye packets (TTL 0, 10.1) on stop,
// rename and loss of a family's addresses. The interface's addresses are read through
// callbacks, so they can change (DHCP, SLAAC) and the responder re-probes and re-announces.
//
// With `MaxServices` > 0, set_services() gives up to that many service instances: each has
// a shared PTR from its type (`_http._tcp.local`) to its instance name, a unique SRV (to
// the host name) and TXT under the instance name, and the first of each type a shared PTR
// from `_services._dns-sd._udp.local` to the type. SRV and TXT are probed and announced with
// the host's records; a conflict on an instance renames it `Name (2)`, `Name (3)`, ...
// while probing. Answers for PTR queries carry the SRV, TXT and address records as
// additional data, answers for SRV the address records (RFC 6763 12), and answers holding
// shared records wait 20-120 ms (RFC 6762 6).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::mdns {

inline constexpr io::ipv4_address group = io::ipv4_address::from_octets(224, 0, 0, 251);
inline constexpr io::ipv6_address group6 =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
inline constexpr std::uint16_t port = 5353;
inline constexpr std::uint16_t cache_flush = 0x8000, unicast_response = 0x8000;
inline constexpr std::size_t max_ipv6_addresses = 4; // AAAA records owned at once
// RFC 6762 10: the TTL of records that do not name a host (PTR and TXT), 75 minutes.
inline constexpr std::uint32_t service_ttl = 4500;

struct config {
  // Keys the responder's generator for the random initial probe delay (RFC 6762 8.1) and
  // response delays. From the platform entropy source; no default.
  random::key seed;
  const char* hostname = "vtr"; // without ".local"
  std::uint32_t ttl = 120;      // RFC 6762 10: host address records (and SRV, which names one)
  time::duration probe_interval = time::milliseconds(250);
  time::duration max_initial_probe_delay = time::milliseconds(250); // RFC 6762 8.1
  unsigned probes = 3;
  time::duration announce_interval = time::seconds(1);
  unsigned announcements = 2;
  // Wait after a rename before probing the new name. At least 1 s keeps renames under
  // RFC 6762 8.1's limit (15 conflicts in 10 s) without separate throttling.
  time::duration conflict_wait = time::seconds(1);
  time::duration tiebreak_wait = time::seconds(1); // RFC 6762 8.2
  // Whether an address is on the local subnet, called with the address function's context.
  // Messages sent to us by unicast are processed only from on-link sources (RFC 6762 5.5,
  // 11). Null where the composition cannot tell (kernel sockets): all are taken.
  bool (*on_link)(void* ctx, io::ipv4_address a) noexcept = nullptr;
  // How often the address function is read while nothing else happens. Zero: never; the
  // composition then calls address_changed() whenever the address may have changed, and an
  // idle responder takes no timer wakeups.
  time::duration address_poll = time::seconds(1);
};

// The interface's IPv4 address (unspecified: none). May be null for an IPv6 responder.
using address_fn = io::ipv4_address (*)(void* ctx) noexcept;

// For a responder over an IPv6 (dual-stack) socket, called with the address context:
// `addresses` fills `out` with the interface's usable IPv6 addresses (not tentative or
// duplicate) and returns how many; `on_link` says whether a source that is neither
// link-local nor mapped IPv4 is on link (null: all are taken; link-local sources always
// are, mapped ones go to config::on_link).
struct ipv6_options {
  std::size_t (*addresses)(void* ctx, std::span<io::ipv6_address> out) noexcept = nullptr;
  bool (*on_link)(void* ctx, const io::ipv6_address& a) noexcept = nullptr;
};

// A DNS-SD service instance (RFC 6763). The strings and TXT data are borrowed: they must
// outlive the responder.
struct service {
  const char* instance = nullptr; // the instance label, UTF-8, may hold dots ("Living room")
  const char* type = nullptr;     // service and protocol labels, "_http._tcp"
  std::uint16_t port = 0;
  // TXT rdata: length-prefixed strings ("\x07path=/a"); empty: one empty string (6.1).
  std::span<const std::byte> txt = {};
};

enum class state : std::uint8_t { waiting_address, probing, announcing, serving };

// Told of every state change, with the current hostname: the composition's boot milestones
// come from here rather than from polling. The default observer compiles away.
struct no_observer {
  void state_changed(state, const char*) noexcept {}
};

struct responder_stats {
  std::uint64_t received = 0, queries = 0, answered_multicast = 0, answered_unicast = 0,
                legacy_unicast = 0, suppressed = 0, rate_limited = 0, probes = 0, announcements = 0,
                conflicts = 0, malformed = 0, tiebreaks_lost = 0, reprobes = 0, goodbyes = 0,
                nsec_answers = 0, ignored = 0, deferred = 0, refreshed = 0;
  std::uint64_t receive_errors = 0;  // receives that failed (not by deadline or stop)
  std::uint64_t timer_failures = 0;  // a deadline or wait that could not be armed
  std::uint64_t send_failures = 0;   // messages not sent: no free buffer, or the socket failed
  std::uint64_t service_renames = 0; // a service instance renamed after a conflict
};

namespace detail {
// The addresses the host's records hold: an IPv4 responder's, and a dual-stack one's (the
// IPv6 ones sorted, so that two sets compare equal when they hold the same addresses).
struct v4_addresses {
  io::ipv4_address v4{};
  [[nodiscard]] bool empty() const noexcept { return v4.is_any(); }
  bool operator==(const v4_addresses&) const = default;
};
struct dual_addresses {
  io::ipv4_address v4{};
  std::array<io::ipv6_address, max_ipv6_addresses> v6{};
  std::uint8_t n6 = 0;
  [[nodiscard]] bool empty() const noexcept { return v4.is_any() && n6 == 0; }
  bool operator==(const dual_addresses&) const = default;
};
struct no_ipv6_options {};

// Service records as a mask: four bits per service (PTR, SRV, TXT, and the enumeration
// PTR), and the instance names that get an NSEC. Empty without services.
struct service_plan {
  std::uint32_t recs = 0, extra = 0;
  std::uint8_t nsec = 0; // bit s: the NSEC of service s's instance name
  [[nodiscard]] bool empty() const noexcept { return recs == 0 && nsec == 0; }
};
struct no_service_plan {
  [[nodiscard]] static bool empty() noexcept { return true; }
};
// One service's names and state.
struct service_entry {
  const service* def = nullptr;
  char label[64]{}; // the instance label now (renamed after conflicts)
  unsigned renames = 0;
  dns::name type_name{};          // _http._tcp.local
  dns::name instance{};           // <label>._http._tcp.local
  dns::name announced_instance{}; // the name the announced records carry
  bool lists_type = false;        // first of its type: owns the enumeration PTR
};
template <std::size_t N>
struct service_table {
  std::array<service_entry, N> s{};
  std::size_t n = 0;
  dns::name enumeration{};        // _services._dns-sd._udp.local
  time::instant last[2][4 * N]{}; // the last multicast of each service record, per family
  bool running = false;           // set_services is refused while run() runs
};
struct no_services {};
} // namespace detail

// `Frames`: where the responder's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the responder.
// `MaxServices`: how many DNS-SD service instances it can advertise (0: none, and no code or
// storage for them).
template <io::datagram_socket Socket, io::timer_service Timers, class Observer = no_observer,
          class Frames = vtr::alloc::default_pool, std::size_t MaxServices = 0>
class responder {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(MaxServices <= 8, "four bits per service in a 32-bit mask");

public:
  using endpoint = typename Socket::endpoint_type;
  using address_type = typename endpoint::address_type;
  static constexpr bool dual_stack = std::is_same_v<endpoint, io::ipv6_endpoint>;
  static constexpr bool with_services = MaxServices > 0;
  static_assert(dual_stack || std::is_same_v<endpoint, io::ipv4_endpoint>);

  // Over an IPv4 socket.
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, void* ctx, const config& c,
            Observer obs = {}, Frames& frames = vtr::default_frames) noexcept
    requires(!dual_stack)
      : responder(s, t, pool, addr, {}, ctx, c, obs, frames, 0) {}
  // Over a dual-stack IPv6 socket: `addr` may be null (no IPv4 address, no A record).
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, ipv6_options v6, void* ctx,
            const config& c, Observer obs = {}, Frames& frames = vtr::default_frames) noexcept
    requires(dual_stack)
      : responder(s, t, pool, addr, v6, ctx, c, obs, frames, 0) {}

  // The service instances to advertise, before run(). False (and none kept) if there are
  // more than MaxServices, a field is missing, or a name does not fit (an instance label
  // over 63 bytes, a name over 255).
  bool set_services(std::span<const service> list) noexcept
    requires(with_services)
  {
    if (svc_.running) // the old records would go without goodbyes, the new ones unprobed
      return false;
    svc_.n = 0;
    if (list.size() > MaxServices)
      return false;
    for (std::size_t i = 0; i < list.size(); ++i) {
      detail::service_entry& e = svc_.s[i];
      e = {};
      e.def = &list[i];
      if (!list[i].instance || !list[i].type || !valid_type(list[i].type) ||
          !valid_txt(list[i].txt))
        return false; // the label's length is checked by build_instance
      char t[32];
      const std::size_t tl = std::strlen(list[i].type); // at most 21 (valid_type)
      std::memcpy(t, list[i].type, tl);
      std::memcpy(t + tl, ".local", 7);
      if (!e.type_name.assign(t))
        return false;
      e.lists_type = true;
      for (std::size_t j = 0; j < i; ++j)
        if (equal(svc_.s[j].type_name, e.type_name))
          e.lists_type = false;
      const std::size_t il = std::strlen(list[i].instance);
      if (il >= sizeof e.label)
        return false;
      for (std::size_t k = 0; k < il; ++k) { // no ASCII control characters (RFC 6763 4.1.1)
        const auto c = static_cast<unsigned char>(list[i].instance[k]);
        if (c < 0x20 || c == 0x7f)
          return false;
      }
      std::memcpy(e.label, list[i].instance, il + 1);
      if (!build_instance(e))
        return false;
    }
    if (!services_fit(list.size()))
      return false;
    svc_.n = list.size();
    return true;
  }
  // Service `i`'s instance label now (after renames), or null.
  [[nodiscard]] const char* instance_name(std::size_t i) const noexcept
    requires(with_services)
  {
    return i < svc_.n ? svc_.s[i].label : nullptr;
  }

  [[nodiscard]] const char* hostname() const noexcept { return label_; } // current, without .local
  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const responder_stats& stats() const noexcept { return stats_; }

  // The composition reports link state. On link return the name is probed and announced
  // again (RFC 6762 13: the host may now share a link with another owner of the name).
  void link_changed(bool up) noexcept {
    if (up) {
      relink_ = true;
      address_changed();
    }
  }
  // The address may have changed: the responder reads it at once instead of at its next
  // poll (config::address_poll).
  void address_changed() noexcept {
    if (wake_)
      wake_->request_cancel();
  }

  vtr::task<void> run(io::cancel_token stop) {
    time::instant next = timers_->now();
    // One block for every received message's handle() frame (decision 0040).
    handle_frames frames(frames_.get());
    if constexpr (with_services)
      svc_.running = true;
    while (!stop.requested()) {
      const address_set a = read_addresses();
      if (relink_ && a == address_ && !a.empty()) {
        relink_ = false;
        ++stats_.reprobes;
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() +
               time::microseconds(rng_.between(0, cfg_.max_initial_probe_delay.count_us()));
      }
      relink_ = false;
      if (a != address_) {
        // A changed address replaces the old in caches through the cache-flush bit of the
        // announcements, so a goodbye is sent only for a type whose records all go away
        // (8.4): every record when the interface loses its last address.
        if (announced_) {
          const mask gone = lost_types(a);
          if (gone != 0)
            co_await goodbye(gone, a.empty() ? all_services() : 0);
        }
        deferred_.active = false;
        address_ = a;
        set_state(a.empty() ? state::waiting_address : state::probing);
        step_ = 0;
        // RFC 6762 8.1: wait a random 0-250 ms before the first probe, so hosts that start
        // together do not probe in lockstep.
        next = timers_->now() +
               time::microseconds(rng_.between(0, cfg_.max_initial_probe_delay.count_us()));
      }
      const time::instant now = timers_->now();
      if (deferred_.active && now >= deferred_.at) {
        co_await send_deferred(now);
        continue;
      }
      if (now >= next) {
        next = act(now);
        if (state_ == state::probing || state_ == state::announcing)
          co_await send_pending();
        continue;
      }
      // Wait for a packet, the next action, address_changed(), or a periodic address check.
      time::instant until = next;
      if (cfg_.address_poll > time::duration::zero())
        until = std::min(until, now + cfg_.address_poll);
      if (deferred_.active)
        until = std::min(until, deferred_.at);
      io::linked_cancel_source src(stop);
      std::optional<typename Timers::deadline> dl;
      if (until != time::instant::max()) {
        dl.emplace(*timers_, src.source(), until);
        // Without its deadline the receive waits for the next packet (or stop): timed
        // actions wait too, degraded but suspended rather than spinning.
        if (!dl->active())
          ++stats_.timer_failures;
      }
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        if (!co_await io::pause_until(*timers_, std::min(until, now + time::seconds(1)), stop))
          ++stats_.timer_failures;
        continue;
      }
      wake_ = &src.source();
      auto c = co_await sock_->receive_from(std::move(l), src.token());
      wake_ = nullptr;
      if (!c.status) {
        // The deadline or stop cancels the receive; any other failure is not a timeout and
        // waits out the same time, so a broken socket cannot spin the loop.
        if (c.status.error() != io::error::canceled) {
          ++stats_.receive_errors;
          if (!co_await io::pause_until(*timers_, until, stop))
            ++stats_.timer_failures;
        }
        continue;
      }
      ++stats_.received;
      if (from_self(c.status->source))
        continue; // our own multicast looped back (a local querier uses another port)
      switch (co_await handle(std::allocator_arg, frames, c.buffer.bytes(), c.status->source,
                              c.status->destination)) {
      case verdict::none:
        break;
      case verdict::rename: // a response defends the name while we probe it
        ++stats_.conflicts;
        if (announced_)
          co_await goodbye(records_of(announced_set_), announced_services_);
        set_label(++rename_);
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() + cfg_.conflict_wait;
        break;
      case verdict::rename_service: // a response defends an instance name while we probe it
        ++stats_.conflicts;
        if constexpr (with_services) {
          const std::size_t s = conflict_service_;
          const svc_mask its = service_bits(s) & announced_services_;
          if (announced_ && its != 0)
            co_await goodbye(0, its);
          announced_services_ &= ~its;
          ++stats_.service_renames;
          rename_service(svc_.s[s]);
        }
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() + cfg_.conflict_wait;
        break;
      case verdict::reprobe: // conflict after probing: probe the same names again (9)
        ++stats_.conflicts;
        ++stats_.reprobes;
        set_state(state::probing);
        step_ = 0;
        next = timers_->now();
        break;
      case verdict::defer: // lost a simultaneous-probe tie-break (8.2)
        ++stats_.tiebreaks_lost;
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() + cfg_.tiebreak_wait;
        break;
      }
    }
    if (announced_)
      co_await goodbye(records_of(announced_set_), announced_services_);
    if constexpr (with_services)
      svc_.running = false;
  }

private:
  using address_set = std::conditional_t<dual_stack, detail::dual_addresses, detail::v4_addresses>;
  using v6_options = std::conditional_t<dual_stack, ipv6_options, detail::no_ipv6_options>;
  using svc_plan = std::conditional_t<with_services, detail::service_plan, detail::no_service_plan>;
  using svc_storage =
      std::conditional_t<with_services, detail::service_table<MaxServices>, detail::no_services>;
  using svc_mask = std::uint32_t;

  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, v6_options v6, void* ctx,
            const config& c, Observer obs, Frames& frames, int) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), addr_fn_(addr), addr_ctx_(ctx), cfg_(c), rng_(c.seed),
        observer_(obs), frames_(frames), v6_(v6) {
    set_label(0);
    if constexpr (with_services)
      svc_.enumeration.assign("_services._dns-sd._udp.local");
    // Everything we send, unicast replies included, leaves with IP TTL (hop limit) 255
    // (RFC 6762 11), so a receiver can tell it came from the local link. A socket without
    // per-socket TTL leaves it to its transport (multicast goes out with 255 on the native
    // stack).
    if constexpr (requires { s.set_ttl(std::uint8_t{255}); })
      (void)s.set_ttl(std::uint8_t{255});
    else if constexpr (requires { s.set_hop_limit(std::uint8_t{255}); })
      s.set_hop_limit(std::uint8_t{255});
  }

  // The records of our name, as a mask: bit 0 the A record, bit 1 + i the AAAA record of
  // the set's i-th IPv6 address.
  using mask = std::uint8_t;
  static constexpr mask a_bit = 1, aaaa_bits = 0x1e;
  static constexpr unsigned families = dual_stack ? 2 : 1; // 0: IPv4 (mapped), 1: IPv6
  static constexpr unsigned kind_a = 0, kind_aaaa = 1, kind_nsec = dual_stack ? 2 : 1;
  static constexpr unsigned kinds = kind_nsec + 1; // rate-limited separately (RFC 6762 6)
  // Service records: bit 4s + k, k being one of these.
  static constexpr unsigned svc_ptr = 0, svc_srv = 1, svc_txt = 2, svc_enum = 3;
  static constexpr svc_mask svc_bit(std::size_t s, unsigned k) noexcept {
    return svc_mask{1} << (4 * s + k);
  }
  static constexpr svc_mask svc_shared = 0x99999999u; // PTR and enumeration PTR bits
  static constexpr svc_mask svc_ptrs = 0x11111111u, svc_srvs = 0x22222222u;

  static mask records_of(const address_set& s) noexcept {
    mask m = s.v4.is_any() ? 0 : a_bit;
    if constexpr (dual_stack)
      m |= static_cast<mask>(((1u << s.n6) - 1u) << 1);
    return m;
  }
  // The families in which the set has an address, as a mask (bit f: family f).
  static unsigned families_of(const address_set& s) noexcept {
    unsigned f = s.v4.is_any() ? 0u : 1u;
    if constexpr (dual_stack)
      f |= s.n6 != 0 ? 2u : 0u;
    return f;
  }
  static endpoint group_of(unsigned f) noexcept {
    if constexpr (dual_stack)
      return f == 0 ? endpoint{io::ipv6_address::mapped(group), port} : endpoint{group6, port};
    else
      return endpoint{group, port};
  }
  static unsigned family_of(const address_type& a) noexcept {
    if constexpr (dual_stack)
      return a.is_v4_mapped() ? 0u : 1u;
    else
      return 0u;
  }
  static bool is_group(const address_type& a) noexcept {
    if constexpr (dual_stack)
      return a == io::ipv6_address::mapped(group) || a == group6;
    else
      return a == group;
  }
  static unsigned count(mask m) noexcept { return static_cast<unsigned>(std::popcount(m)); }

  // Every service record we have, and service `s`'s.
  svc_mask service_bits(std::size_t s) const noexcept {
    if constexpr (with_services) {
      svc_mask m = svc_bit(s, svc_ptr) | svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
      if (svc_.s[s].lists_type)
        m |= svc_bit(s, svc_enum);
      return m;
    } else {
      (void)s;
      return 0;
    }
  }
  svc_mask all_services() const noexcept {
    svc_mask m = 0;
    if constexpr (with_services)
      for (std::size_t s = 0; s < svc_.n; ++s)
        m |= service_bits(s);
    return m;
  }

  address_set read_addresses() noexcept {
    address_set s{};
    if (addr_fn_)
      s.v4 = addr_fn_(addr_ctx_);
    if constexpr (dual_stack) {
      if (v6_.addresses) {
        std::array<io::ipv6_address, max_ipv6_addresses> got{};
        const std::size_t n = std::min(v6_.addresses(addr_ctx_, got), got.size());
        std::sort(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(n));
        for (std::size_t i = 0; i < n; ++i)
          if (!got[i].is_any() && (s.n6 == 0 || s.v6[s.n6 - 1] != got[i]))
            s.v6[s.n6++] = got[i];
      }
    }
    return s;
  }
  // The announced records whose type has no record in `next`: those need a goodbye, the
  // rest are replaced by the cache-flush announcements of `next`.
  mask lost_types(const address_set& next) const noexcept {
    const mask had = records_of(announced_set_), now = records_of(next);
    mask gone = 0;
    if ((had & a_bit) && !(now & a_bit))
      gone |= a_bit;
    if ((had & aaaa_bits) && !(now & aaaa_bits))
      gone |= had & aaaa_bits;
    return gone;
  }
  // Our own message: from port 5353 and one of our addresses.
  bool from_self(const endpoint& from) const noexcept {
    if (from.port() != port || address_.empty())
      return false;
    if constexpr (dual_stack) {
      if (from.address().is_v4_mapped())
        return !address_.v4.is_any() && from.address().v4() == address_.v4;
      return find6(from.address().bytes.data(), 16) >= 0;
    } else {
      return from.address() == address_.v4;
    }
  }
  bool on_link(const address_type& a) const noexcept {
    if constexpr (dual_stack) {
      if (a.is_v4_mapped())
        return !cfg_.on_link || cfg_.on_link(addr_ctx_, a.v4());
      return a.is_link_local() || !v6_.on_link || v6_.on_link(addr_ctx_, a);
    } else {
      return !cfg_.on_link || cfg_.on_link(addr_ctx_, a);
    }
  }
  // The index of our IPv6 address with these 16 bytes, or -1.
  int find6(const void* rdata, std::size_t size) const noexcept {
    if constexpr (dual_stack) {
      if (size == 16)
        for (unsigned i = 0; i < address_.n6; ++i)
          if (std::memcmp(address_.v6[i].bytes.data(), rdata, 16) == 0)
            return static_cast<int>(i);
    }
    (void)rdata;
    (void)size;
    return -1;
  }
  // Our record matching a received one of our name (its bit), 0 for a type we do not own,
  // or nullopt for a type we own with data that is not ours (a conflict, RFC 6762 9).
  std::optional<mask> ours(const dns::reader::record& rr) const noexcept {
    if (rr.type == dns::type_a) {
      if (address_.v4.is_any())
        return mask{0};
      if (rr.rdata.size() == 4 && load_be32(rr.rdata.data()) == address_.v4.value)
        return a_bit;
      return std::nullopt;
    }
    if constexpr (dual_stack) {
      if (rr.type == dns::type_aaaa) {
        if (address_.n6 == 0)
          return mask{0};
        const int i = find6(rr.rdata.data(), rr.rdata.size());
        if (i >= 0)
          return static_cast<mask>(2u << i);
        return std::nullopt;
      }
    }
    return mask{0};
  }

  // label_ = hostname, or hostname-(n+1) after n conflicts; name_ = label_.local
  void set_state(state s) noexcept {
    const bool changed = s != state_;
    state_ = s;
    if (changed)
      observer_.state_changed(s, label_);
  }

  void set_label(unsigned n) noexcept {
    std::size_t i = 0;
    for (const char* p = cfg_.hostname; *p && i < 50; ++p)
      label_[i++] = *p;
    if (n > 0) {
      char digits[12];
      int d = 0;
      for (unsigned v = n + 1; v; v /= 10)
        digits[d++] = static_cast<char>('0' + v % 10);
      label_[i++] = '-';
      while (d)
        label_[i++] = digits[--d];
    }
    label_[i] = '\0';
    char full[72];
    std::memcpy(full, label_, i);
    std::memcpy(full + i, ".local", 7);
    name_.assign(full);
  }

  // The instance name: the label as one label (dots and all), then the type name.
  // `_name._tcp` or `_name._udp`, the name 1-15 bytes of letters, digits and hyphens with
  // at least one letter, no hyphen first, last or next to another (RFC 6763 7, RFC 6335 5.1).
  static bool valid_type(const char* t) noexcept {
    if (t[0] != '_')
      return false;
    std::size_t n = 1;
    bool letter = false;
    while (t[n] != '\0' && t[n] != '.') {
      const char c = t[n];
      const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
      letter = letter || alpha;
      if (c == '-' ? (n == 1 || t[n - 1] == '-') : !(alpha || (c >= '0' && c <= '9')))
        return false;
      ++n;
    }
    if (!letter || n > 16 || t[n] != '.' || t[n - 1] == '-') // no letter: also empty
      return false;
    const char* p = t + n + 1; // the freestanding runtimes have no strcmp
    return p[0] == '_' && ((p[1] == 't' && p[2] == 'c') || (p[1] == 'u' && p[2] == 'd')) &&
           p[3] == 'p' && p[4] == '\0';
  }
  // TXT rdata: length-prefixed strings that end exactly at its end (RFC 6763 6.1).
  static bool valid_txt(std::span<const std::byte> txt) noexcept {
    std::size_t at = 0;
    while (at < txt.size())
      at += 1 + std::to_integer<std::size_t>(txt[at]);
    return at == txt.size();
  }
  // Whether the largest message we send (a probe or an announcement carrying every record,
  // the names at their longest after renames, every IPv6 address) fits one of the pool's
  // buffers: a message that does not fit is not sent at all.
  bool services_fit(std::size_t n) const noexcept {
    const std::size_t host = name_.size + 8;    // a rename adds "-N"
    std::size_t need = 12 + (host + 4) +        // header, the host question
                       (host + 14) +            // A
                       (host + 10 + host + 10); // NSEC
    if constexpr (dual_stack)
      need += max_ipv6_addresses * (host + 26);
    constexpr std::size_t enum_name = 30; // _services._dns-sd._udp.local
    for (std::size_t s = 0; s < n; ++s) {
      const detail::service_entry& e = svc_.s[s];
      // The label at its longest: a rename appends " (N)" (rename_service, up to 63 bytes).
      const std::size_t inst =
          1 + std::min<std::size_t>(63, std::strlen(e.label) + 13) + e.type_name.size;
      need += (inst + 4) +                                                // probe question
              (e.type_name.size + 10 + inst) +                            // PTR
              (inst + 16 + host) +                                        // SRV
              (inst + 10 + std::max<std::size_t>(1, e.def->txt.size())) + // TXT
              (enum_name + 10 + e.type_name.size) +                       // enumeration PTR
              (inst + 10 + inst + 9);                                     // NSEC
    }
    return need <= pool_->buffer_size();
  }
  static bool build_instance(detail::service_entry& e) noexcept {
    const std::size_t len = std::strlen(e.label);
    if (len == 0 || len > 63 || 1 + len + e.type_name.size > dns::max_name)
      return false;
    e.instance.bytes[0] = static_cast<std::uint8_t>(len);
    std::memcpy(e.instance.bytes + 1, e.label, len);
    std::memcpy(e.instance.bytes + 1 + len, e.type_name.bytes, e.type_name.size);
    e.instance.size = 1 + len + e.type_name.size;
    return true;
  }
  // `Name (2)`, `Name (3)`, ... (RFC 6763 13 style), the base cut to fit 63 bytes.
  static void rename_service(detail::service_entry& e) noexcept {
    ++e.renames;
    char suffix[16];
    int d = 0;
    char digits[12];
    for (unsigned v = e.renames + 1; v; v /= 10)
      digits[d++] = static_cast<char>('0' + v % 10);
    std::size_t k = 0;
    suffix[k++] = ' ';
    suffix[k++] = '(';
    while (d)
      suffix[k++] = digits[--d];
    suffix[k++] = ')';
    std::size_t base = std::strlen(e.def->instance);
    if (base + k > 63) {
      base = 63 - k;
      // Not inside a UTF-8 character (RFC 6763 4.1.1): back up over continuation bytes.
      while (base > 0 && (static_cast<unsigned char>(e.def->instance[base]) & 0xc0) == 0x80)
        --base;
    }
    std::memcpy(e.label, e.def->instance, base);
    std::memcpy(e.label + base, suffix, k);
    e.label[base + k] = '\0';
    (void)build_instance(e);
  }

  // Advances probing/announcing; returns when to act next.
  time::instant act(time::instant now) noexcept {
    pending_ = pending::none;
    switch (state_) {
    case state::waiting_address:
    case state::serving:
      return time::instant::max();
    case state::probing:
      if (step_ < cfg_.probes) {
        pending_ = pending::probe;
        ++step_;
        return now + cfg_.probe_interval;
      }
      set_state(state::announcing);
      step_ = 0;
      [[fallthrough]];
    case state::announcing:
      if (step_ < cfg_.announcements) {
        pending_ = pending::announce;
        ++step_;
        return now + cfg_.announce_interval;
      }
      set_state(state::serving);
      return time::instant::max();
    }
    return time::instant::max();
  }

  // Writes the records of `m` from `s` under name `n`, A first, then AAAA in address order.
  static void write_records(dns::writer& w, const dns::name& n, const address_set& s, mask m,
                            std::uint16_t cls, std::uint32_t ttl) noexcept {
    if (m & a_bit) {
      std::byte b[4];
      store_be32(b, s.v4.value);
      w.write_record(n, dns::type_a, cls, ttl, b);
    }
    if constexpr (dual_stack) {
      for (unsigned i = 0; i < s.n6; ++i)
        if (m & (2u << i))
          w.write_record(n, dns::type_aaaa, cls, ttl, std::as_bytes(std::span(s.v6[i].bytes)));
    }
  }
  static std::span<const std::byte> as_rdata(const dns::name& n) noexcept {
    return {reinterpret_cast<const std::byte*>(n.bytes), n.size};
  }
  // The TXT rdata of a service: its own, or one empty string (RFC 6763 6.1).
  static std::span<const std::byte> txt_of(const service& d) noexcept {
    static constexpr std::byte empty[1] = {std::byte{0}};
    return d.txt.empty() ? std::span<const std::byte>(empty) : d.txt;
  }
  // SRV rdata (RFC 2782): priority 0, weight 0, the port, the host name.
  static std::size_t srv_rdata(std::byte* out, std::uint16_t p, const dns::name& host) noexcept {
    store_be16(out, 0);
    store_be16(out + 2, 0);
    store_be16(out + 4, p);
    std::memcpy(out + 6, host.bytes, host.size);
    return 6 + host.size;
  }
  // Writes the service records of `m`. `old`: the announced names (for a goodbye). Unique
  // records (SRV, TXT) take the cache-flush bit when `flush`; `ttl_cap` limits every TTL.
  void write_services(dns::writer& w, svc_mask m, bool flush, std::uint32_t ttl_cap,
                      bool old) const noexcept {
    if constexpr (with_services) {
      const auto unique = static_cast<std::uint16_t>(dns::class_in | (flush ? cache_flush : 0));
      for (std::size_t s = 0; s < svc_.n; ++s) {
        const detail::service_entry& e = svc_.s[s];
        const dns::name& inst = old ? e.announced_instance : e.instance;
        if (m & svc_bit(s, svc_ptr))
          w.write_record(e.type_name, dns::type_ptr, dns::class_in, std::min(service_ttl, ttl_cap),
                         as_rdata(inst));
        if (m & svc_bit(s, svc_srv)) {
          std::byte b[6 + dns::max_name + 1];
          const std::size_t n = srv_rdata(b, e.def->port, old ? announced_name_ : name_);
          w.write_record(inst, dns::type_srv, unique, std::min(cfg_.ttl, ttl_cap), {b, n});
        }
        if (m & svc_bit(s, svc_txt))
          w.write_record(inst, dns::type_txt, unique, std::min(service_ttl, ttl_cap),
                         txt_of(*e.def));
        if (m & svc_bit(s, svc_enum))
          w.write_record(svc_.enumeration, dns::type_ptr, dns::class_in,
                         std::min(service_ttl, ttl_cap), as_rdata(e.type_name));
      }
    } else {
      (void)w, (void)m, (void)flush, (void)ttl_cap, (void)old;
    }
  }

  // NSEC (RFC 6762 6.1, RFC 4034 4.1): next name is our own, and the type bitmap holds the
  // types we have: A (window 0, byte 0, bit 1) and AAAA (byte 3, bit 4).
  std::span<const std::byte> nsec_rdata() noexcept {
    std::memcpy(nsec_bytes_, name_.bytes, name_.size);
    std::size_t n = name_.size;
    const mask m = records_of(address_);
    const bool aaaa = (m & aaaa_bits) != 0;
    nsec_bytes_[n++] = std::byte{0};
    nsec_bytes_[n++] = std::byte{static_cast<std::uint8_t>(aaaa ? 4 : 1)};
    nsec_bytes_[n++] = std::byte{static_cast<std::uint8_t>((m & a_bit) ? 0x40 : 0)};
    if (aaaa) {
      nsec_bytes_[n++] = std::byte{0};
      nsec_bytes_[n++] = std::byte{0};
      nsec_bytes_[n++] = std::byte{0x08};
    }
    return {nsec_bytes_, n};
  }
  // An instance name's NSEC: TXT (byte 2, bit 0) and SRV (byte 4, bit 1).
  std::span<const std::byte> service_nsec_rdata(const dns::name& inst) noexcept {
    std::memcpy(nsec_bytes_, inst.bytes, inst.size);
    std::size_t n = inst.size;
    const std::uint8_t bitmap[7] = {0, 5, 0, 0, 0x80, 0, 0x40};
    for (std::uint8_t b : bitmap)
      nsec_bytes_[n++] = std::byte{b};
    return {nsec_bytes_, n};
  }

  // TTL 0 for the announced records in `gone` and `services`, so caches drop them within a
  // second (RFC 6762 10.1). No cache-flush bit: the goodbye is about our data only.
  vtr::task<void> goodbye(mask gone, svc_mask services) {
    if (gone == records_of(announced_set_) && gone != 0)
      announced_ = false;
    ++stats_.goodbyes;
    const address_set old = announced_set_;
    const dns::name old_name = announced_name_;
    const auto n = static_cast<std::uint16_t>(count(gone) + std::popcount(services));
    auto fill = [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n, 0, 0});
      write_records(w, old_name, old, gone, dns::class_in, 0);
      write_services(w, services, false, 0, true);
    };
    co_await emit_groups(announced_fams_, fill);
    if (!announced_)
      announced_services_ = 0;
  }

  // A probe or announcement that did not go out (no free buffer, a failing socket) is not
  // counted as sent: its step is taken back, so the next action sends it again. Without
  // this the responder could claim its name having sent no probe (RFC 6762 8.1).
  vtr::task<void> send_pending() {
    const mask all = records_of(address_);
    const svc_mask svcs = all_services();
    const std::size_t nsvc = std::popcount(svcs & ~(svc_shared)) / 2; // services: SRV + TXT
    const unsigned fams = families_of(address_);
    if (pending_ == pending::probe) {
      if (step_ == 1)
        last_qu_ = timers_->now();
      const auto qd = static_cast<std::uint16_t>(1 + nsvc);
      const auto ns = static_cast<std::uint16_t>(count(all) + 2 * nsvc);
      auto fill = [&](dns::writer& w) {
        w.write_header({0, 0, qd, 0, ns, 0});
        // QU on the first probe (RFC 6762 8.1); every record we propose in the authority
        // section, for the tie-break (8.2): the host's, then each instance's SRV and TXT.
        const auto qc =
            static_cast<std::uint16_t>(dns::class_in | (step_ == 1 ? unicast_response : 0));
        w.write_question(name_, dns::type_any, qc);
        if constexpr (with_services)
          for (std::size_t s = 0; s < svc_.n; ++s)
            w.write_question(svc_.s[s].instance, dns::type_any, qc);
        write_records(w, name_, address_, all, dns::class_in, cfg_.ttl);
        write_services(w, svcs & ~svc_shared, false, ~std::uint32_t{0}, false);
      };
      if (co_await emit_groups(fams, fill))
        ++stats_.probes;
      else
        --step_;
    } else if (pending_ == pending::announce) {
      const auto an = static_cast<std::uint16_t>(count(all) + std::popcount(svcs));
      auto fill = [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, an, 0, 0});
        write_records(w, name_, address_, all, dns::class_in | cache_flush, cfg_.ttl);
        write_services(w, svcs, true, ~std::uint32_t{0}, false);
      };
      if (co_await emit_groups(fams, fill)) {
        ++stats_.announcements;
        const time::instant now = timers_->now();
        svc_plan sp{};
        if constexpr (with_services)
          sp.recs = svcs;
        for (unsigned f = 0; f < families; ++f)
          if (fams & (1u << f))
            mark_multicast(f, all, false, sp, now);
        announced_ = true;
        announced_name_ = name_;
        announced_set_ = address_;
        announced_fams_ = static_cast<std::uint8_t>(fams);
        announced_services_ = svcs;
        if constexpr (with_services)
          for (std::size_t s = 0; s < svc_.n; ++s)
            svc_.s[s].announced_instance = svc_.s[s].instance;
      } else {
        --step_;
      }
    }
    pending_ = pending::none;
  }

  // True if the message went out.
  template <class Fill>
  vtr::task<bool> emit(endpoint to, Fill&& fill) {
    return emit_to(to, 0, fill);
  }
  // To the group of every family in `fams`; true if every message went out.
  template <class Fill>
  vtr::task<bool> emit_groups(unsigned fams, Fill& fill) {
    return emit_to(endpoint{}, fams, fill);
  }
  // One frame for either (a coroutine calling another would add one).
  template <class Fill>
  vtr::task<bool> emit_to(endpoint to, unsigned fams, Fill& fill) {
    bool ok = true;
    for (unsigned f = 0; f < (fams == 0 ? 1u : families); ++f) {
      if (fams != 0 && !(fams & (1u << f)))
        continue;
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        ++stats_.send_failures;
        ok = false;
        continue;
      }
      dns::writer w(l.spare());
      fill(w);
      if (!w.ok()) {
        ok = false;
        continue;
      }
      l.commit(static_cast<std::uint32_t>(w.size()));
      auto r = co_await sock_->send_to(std::move(l), fams == 0 ? to : group_of(f));
      if (!r.status) {
        ++stats_.send_failures;
        ok = false;
      }
    }
    co_return ok;
  }

  enum class verdict : std::uint8_t { none, rename, rename_service, reprobe, defer };

  // What an answer holds: host records (`recs`) with the host's NSEC and `extra` as
  // additional data, or the host's NSEC alone (`nsec`, when `recs` is empty); and the
  // service records, their additional records and instance NSECs.
  struct plan {
    mask recs = 0, extra = 0;
    bool nsec = false;
    [[no_unique_address]] svc_plan svc{};
    [[nodiscard]] bool empty() const noexcept { return recs == 0 && !nsec && svc.empty(); }
  };
  struct counts {
    std::uint16_t an, ar;
  };
  static counts answer_counts(const plan& p) noexcept {
    unsigned an = count(p.recs) + (p.recs == 0 && p.nsec ? 1u : 0u);
    unsigned ar = p.recs != 0 ? 1 + count(p.extra) : count(p.extra);
    if constexpr (with_services) {
      an += static_cast<unsigned>(std::popcount(p.svc.recs) + std::popcount(p.svc.nsec));
      ar += static_cast<unsigned>(std::popcount(p.svc.extra & ~p.svc.recs));
    }
    return {static_cast<std::uint16_t>(an), static_cast<std::uint16_t>(ar)};
  }
  // Answer section: host records or the host's NSEC, service records, instance NSECs;
  // additional: the host's NSEC (with host records), the other host records, the service
  // records' companions. `flush`: the cache-flush bit on unique records; `ttl_cap` limits
  // every TTL (10 for legacy unicast).
  void write_answer(dns::writer& w, const plan& p, bool flush, std::uint32_t ttl_cap) noexcept {
    const auto cls = static_cast<std::uint16_t>(dns::class_in | (flush ? cache_flush : 0));
    const std::uint32_t ttl = std::min(cfg_.ttl, ttl_cap);
    if (p.recs != 0)
      write_records(w, name_, address_, p.recs, cls, ttl);
    else if (p.nsec)
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
    if constexpr (with_services) {
      write_services(w, p.svc.recs, flush, ttl_cap, false);
      for (std::size_t s = 0; s < svc_.n; ++s)
        if (p.svc.nsec & (1u << s))
          w.write_record(svc_.s[s].instance, dns::type_nsec, cls, std::min(service_ttl, ttl_cap),
                         service_nsec_rdata(svc_.s[s].instance));
    }
    if (p.recs != 0)
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
    write_records(w, name_, address_, p.extra, cls, ttl);
    if constexpr (with_services)
      write_services(w, p.svc.extra & ~p.svc.recs, flush, ttl_cap, false);
  }

  // A record a rival proposes in its probe's authority section (RFC 6762 8.2), A or AAAA.
  struct proposed {
    std::uint16_t type = 0;
    std::uint8_t size = 0;
    std::byte data[16]{};
  };
  static constexpr std::size_t max_rival_records = 8;
  static bool proposed_less(const proposed& a, const proposed& b) noexcept {
    if (a.type != b.type)
      return a.type < b.type;
    const int c = std::memcmp(a.data, b.data, std::min(a.size, b.size));
    return c != 0 ? c < 0 : a.size < b.size;
  }
  // RFC 6762 8.2: both sides' records sorted by class, type and data, compared in turn; the
  // first difference decides, and a side with records left over wins. True if the rival's
  // data is the later (we lose and wait).
  bool rival_wins(std::span<proposed> rival) const noexcept {
    std::array<proposed, 1 + max_ipv6_addresses> own{};
    std::size_t n = 0;
    if (!address_.v4.is_any()) {
      own[n] = {dns::type_a, 4, {}};
      store_be32(own[n++].data, address_.v4.value);
    }
    if constexpr (dual_stack) {
      for (unsigned i = 0; i < address_.n6; ++i) {
        own[n] = {dns::type_aaaa, 16, {}};
        std::memcpy(own[n++].data, address_.v6[i].bytes.data(), 16);
      }
    }
    std::sort(rival.begin(), rival.end(), proposed_less);
    for (std::size_t i = 0; i < n && i < rival.size(); ++i) {
      if (proposed_less(own[i], rival[i]))
        return true;
      if (proposed_less(rival[i], own[i]))
        return false;
    }
    return rival.size() > n;
  }

  // An SRV record's rdata in uncompressed form (its target name expanded), into `out`; its
  // size, or 0 if it cannot be read.
  static std::size_t canonical_rdata(std::span<const std::byte> msg, const dns::reader::record& rr,
                                     std::byte* out, std::size_t room) noexcept {
    if (rr.rdata.size() < 7 || room < 6 + dns::max_name + 1)
      return 0;
    std::memcpy(out, rr.rdata.data(), 6);
    dns::reader r(msg);
    r.seek(static_cast<std::size_t>(rr.rdata.data() - msg.data()) + 6);
    dns::name target;
    if (!r.read_name(target))
      return 0;
    std::memcpy(out + 6, target.bytes, target.size);
    return 6 + target.size;
  }
  // Whether a received SRV or TXT under service `s`'s instance name holds our data.
  bool same_service_data(std::span<const std::byte> msg, const dns::reader::record& rr,
                         std::size_t s) const noexcept {
    if constexpr (with_services) {
      const service& d = *svc_.s[s].def;
      if (rr.type == dns::type_txt) {
        const auto t = txt_of(d);
        return rr.rdata.size() == t.size() && std::memcmp(rr.rdata.data(), t.data(), t.size()) == 0;
      }
      std::byte got[6 + dns::max_name + 1];
      const std::size_t n = canonical_rdata(msg, rr, got, sizeof got);
      if (n < 7 || load_be16(got) != 0 || load_be16(got + 2) != 0 || load_be16(got + 4) != d.port)
        return false;
      dns::name target;
      std::memcpy(target.bytes, got + 6, n - 6);
      target.size = n - 6;
      return equal(target, name_);
    } else {
      (void)msg, (void)rr, (void)s;
      return true;
    }
  }
  // RFC 6762 8.2 for an instance name: our TXT and SRV against the rival's records of that
  // name, sorted by type and data. True if the rival wins.
  bool service_rival_wins(std::span<const std::byte> msg, std::size_t s,
                          std::span<const dns::reader::record> rival) const noexcept {
    if constexpr (with_services) {
      // An SRV's rdata is expanded into `buf`; any other record's (a TXT of any length) is
      // compared where it lies.
      struct item {
        std::uint16_t type;
        std::size_t size;
        const std::byte* ext; // the data where it lies, or null: in `buf` (moves with it)
        std::byte buf[6 + dns::max_name + 1];
        [[nodiscard]] const std::byte* data() const noexcept { return ext ? ext : buf; }
      };
      std::array<item, 4> theirs{};
      std::size_t n = 0;
      for (const auto& rr : rival)
        if (n < theirs.size()) {
          item& it = theirs[n++];
          it.type = rr.type;
          if (rr.type == dns::type_srv) {
            it.size = canonical_rdata(msg, rr, it.buf, sizeof it.buf);
          } else {
            it.size = rr.rdata.size();
            it.ext = rr.rdata.data();
          }
        }
      const auto less = [](const item& a, const item& b) {
        if (a.type != b.type)
          return a.type < b.type;
        const int c = std::memcmp(a.data(), b.data(), std::min(a.size, b.size));
        return c != 0 ? c < 0 : a.size < b.size;
      };
      std::sort(theirs.begin(), theirs.begin() + static_cast<std::ptrdiff_t>(n), less);
      std::array<item, 2> own{}; // TXT (16) sorts before SRV (33)
      const auto t = txt_of(*svc_.s[s].def);
      own[0].type = dns::type_txt;
      own[0].size = t.size();
      own[0].ext = t.data();
      own[1].type = dns::type_srv;
      own[1].size = srv_rdata(own[1].buf, svc_.s[s].def->port, name_);
      for (std::size_t i = 0; i < own.size() && i < n; ++i) {
        if (less(own[i], theirs[i]))
          return true;
        if (less(theirs[i], own[i]))
          return false;
      }
      return n > own.size();
    } else {
      (void)msg, (void)s, (void)rival;
      return false;
    }
  }

  // Whether a rival's probe (its `count` authority records from `at`) wins the tie-break
  // for any of our instance names.
  bool any_service_rival_wins(std::span<const std::byte> msg, std::size_t at,
                              unsigned count) const noexcept {
    if constexpr (with_services) {
      for (std::size_t s = 0; s < svc_.n; ++s) {
        std::array<dns::reader::record, 4> its{};
        std::size_t k = 0;
        dns::reader r(msg);
        r.seek(at);
        for (unsigned i = 0; i < count; ++i) {
          dns::reader::record rr;
          if (!r.read_record(rr))
            break;
          if (equal(rr.rname, svc_.s[s].instance) && k < its.size())
            its[k++] = rr;
        }
        if (k > 0 && service_rival_wins(msg, s, {its.data(), k}))
          return true;
      }
    } else {
      (void)msg, (void)at, (void)count;
    }
    return false;
  }

  using handle_frames = vtr::alloc::single_instance_over<Frames>;

  // Processes one message and says what it means for our names. Its frame is run()'s
  // reused block.
  vtr::task<verdict> handle(std::allocator_arg_t, handle_frames&, std::span<const std::byte> msg,
                            endpoint from, address_type to) {
    dns::reader r(msg);
    auto h = r.read_header();
    if (!h) {
      ++stats_.malformed;
      co_return verdict::none;
    }
    // Nonzero OPCODE or RCODE: silently ignored (RFC 6762 18.3, 18.11).
    if (h->opcode() != 0 || (h->flags & 0xf) != 0) {
      ++stats_.ignored;
      co_return verdict::none;
    }
    // Sent to us by unicast: only from the local subnet (5.5, 11). The backend may not
    // report the destination (any()); then the message is taken as multicast.
    const bool unicast = !to.is_any() && !is_group(to);
    if (unicast && !on_link(from.address())) {
      ++stats_.ignored;
      co_return verdict::none;
    }
    const unsigned fam = family_of(from.address());
    if (h->is_response()) {
      // Responses come from port 5353 (6); unicast ones only answer our QU probe of the
      // last two seconds (6). Conflicts before our first probe are stale (8.1).
      if (from.port() != port || (unicast && (last_qu_ == time::instant{} ||
                                              timers_->now() - last_qu_ > time::seconds(2)))) {
        ++stats_.ignored;
        co_return verdict::none;
      }
      // Anyone else claiming our name with a record of a type we own whose data is not
      // ours (and a live TTL; a goodbye is no claim) is a conflict: while probing it
      // defends the name, so we rename; after probing we probe again (RFC 6762 9). The
      // same for an instance name's SRV and TXT.
      for (unsigned i = 0; i < h->qdcount; ++i) {
        dns::reader::question q;
        if (!r.read_question(q))
          co_return verdict::none;
      }
      const unsigned records = h->ancount + h->nscount + h->arcount;
      const bool live =
          state_ != state::waiting_address && !(state_ == state::probing && step_ == 0);
      for (unsigned i = 0; i < records; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (rr.ttl == 0 || !live)
          continue;
        // A record of another class is no claim on ours (9: name, rrtype and rrclass), nor
        // is an address record of the wrong size (malformed).
        if ((rr.rclass & 0x7fff) != dns::class_in ||
            (rr.type == dns::type_a && rr.rdata.size() != 4) ||
            (rr.type == dns::type_aaaa && rr.rdata.size() != 16))
          continue;
        if constexpr (with_services) {
          if (rr.type == dns::type_srv || rr.type == dns::type_txt) {
            for (std::size_t s = 0; s < svc_.n; ++s)
              if (equal(rr.rname, svc_.s[s].instance) && !same_service_data(msg, rr, s)) {
                conflict_service_ = s;
                co_return state_ == state::probing ? verdict::rename_service : verdict::reprobe;
              }
            continue;
          }
        }
        if (!equal(rr.rname, name_))
          continue;
        const std::optional<mask> mine = ours(rr);
        if (!mine)
          co_return state_ == state::probing ? verdict::rename : verdict::reprobe;
        // Our own record from another responder with less than half its TTL: announce
        // it, so caches hold the true TTL (6.6).
        if (*mine != 0 && state_ == state::serving && rr.ttl < cfg_.ttl / 2) {
          ++stats_.refreshed;
          plan p{};
          p.recs = *mine;
          defer(timers_->now(), fam, std::nullopt, p);
        }
      }
      co_return verdict::none;
    }
    ++stats_.queries;
    const mask all = records_of(address_);
    mask asked = 0;
    svc_mask svc_asked = 0;
    std::uint8_t svc_nsec = 0;
    bool want_nsec = false, qu = false, any_query = false;
    dns::reader::question match;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      if (!r.read_question(q)) {
        ++stats_.malformed;
        co_return verdict::none;
      }
      const auto cls = static_cast<std::uint16_t>(q.qclass & 0x7fff);
      if (cls != dns::class_in && cls != dns::class_any)
        continue;
      bool ours_q = false;
      if (equal(q.qname, name_)) {
        ours_q = true;
        if (q.type == dns::type_any) {
          asked |= all;
          any_query = true;
        } else if (q.type == dns::type_a && (all & a_bit)) {
          asked |= a_bit;
        } else if (q.type == dns::type_aaaa && (all & aaaa_bits)) {
          asked |= all & aaaa_bits;
        } else {
          want_nsec = true; // a type we do not have (AAAA on IPv4, TXT, ...)
        }
      }
      if constexpr (with_services) {
        const bool ptr = q.type == dns::type_ptr || q.type == dns::type_any;
        for (std::size_t s = 0; s < svc_.n; ++s) {
          const detail::service_entry& e = svc_.s[s];
          if (equal(q.qname, e.instance)) {
            ours_q = true;
            if (q.type == dns::type_any) {
              svc_asked |= svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
              any_query = true;
            } else if (q.type == dns::type_srv) {
              svc_asked |= svc_bit(s, svc_srv);
            } else if (q.type == dns::type_txt) {
              svc_asked |= svc_bit(s, svc_txt);
            } else {
              svc_nsec |= static_cast<std::uint8_t>(1u << s);
            }
          } else if (ptr && equal(q.qname, e.type_name)) {
            ours_q = true;
            svc_asked |= svc_bit(s, svc_ptr);
          } else if (ptr && e.lists_type && equal(q.qname, svc_.enumeration)) {
            ours_q = true;
            svc_asked |= svc_bit(s, svc_enum);
          }
        }
      }
      if (!ours_q)
        continue;
      qu |= (q.qclass & unicast_response) != 0;
      match = q;
    }
    // Known answers (and, for probes, the authority section's proposed records).
    const bool truncated = (h->flags & 0x0200) != 0; // more known answers follow (7.2)
    mask known = 0;
    svc_mask svc_known = 0;
    for (unsigned i = 0; i < h->ancount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (equal(rr.rname, name_) && rr.ttl >= cfg_.ttl / 2) {
        const std::optional<mask> m = ours(rr);
        if (m)
          known |= *m;
      }
      if constexpr (with_services)
        svc_known |= known_service(msg, rr);
    }
    std::array<proposed, max_rival_records> rivals{};
    std::size_t nrival = 0;
    const std::size_t authority_at = r.offset();
    // A probe proposes records for the unique name it asks about (8.1, 8.2): only such a
    // query is answered as one (at once, 250 ms apart), not any with an authority section.
    bool probe = false;
    for (unsigned i = 0; i < h->nscount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (asked != 0 && equal(rr.rname, name_))
        probe = true;
      if constexpr (with_services)
        for (std::size_t s = 0; s < svc_.n; ++s)
          if ((svc_asked & (svc_bit(s, svc_srv) | svc_bit(s, svc_txt))) != 0 &&
              equal(rr.rname, svc_.s[s].instance))
            probe = true;
      const bool address = (rr.type == dns::type_a && rr.rdata.size() == 4) ||
                           (rr.type == dns::type_aaaa && rr.rdata.size() == 16);
      if (address && equal(rr.rname, name_) && nrival < rivals.size()) {
        rivals[nrival].type = rr.type;
        rivals[nrival].size = static_cast<std::uint8_t>(rr.rdata.size());
        std::memcpy(rivals[nrival].data, rr.rdata.data(), rr.rdata.size());
        ++nrival;
      }
    }
    // The instance names' tie-break reads the authority section again, outside this frame.
    const bool svc_rival_wins =
        state_ == state::probing && any_service_rival_wins(msg, authority_at, h->nscount);
    // Known answers continuing a truncated query from the same host take records out of
    // our planned answer, and cancel it when none is left (7.2); further truncated packets
    // extend the wait (18.5).
    if (deferred_.active && deferred_.one_querier && from.address() == deferred_.querier) {
      bool took = (known & deferred_.p.recs) != 0;
      if constexpr (with_services)
        took = took || (svc_known & deferred_.p.svc.recs) != 0;
      if (took) {
        deferred_.p.recs &= static_cast<mask>(~known);
        if constexpr (with_services)
          deferred_.p.svc.recs &= ~svc_known;
        bool left = deferred_.p.recs != 0;
        if constexpr (with_services)
          left = left || deferred_.p.svc.recs != 0;
        if (!left) {
          deferred_.p.nsec = false;
          if constexpr (with_services)
            deferred_.p.svc.nsec = 0;
          deferred_.active = false;
          ++stats_.suppressed;
        }
      } else if (truncated && h->qdcount == 0) {
        deferred_.at =
            timers_->now() + random_between(time::milliseconds(400), time::milliseconds(500));
      }
    }
    if (state_ == state::probing) {
      // Simultaneous probe tie-break (RFC 6762 8.2): the lexicographically later data wins;
      // the loser waits a second and probes again.
      const bool lose = (nrival > 0 && rival_wins({rivals.data(), nrival})) || svc_rival_wins;
      co_return any_query&& lose ? verdict::defer : verdict::none;
    }
    if (state_ == state::waiting_address)
      co_return verdict::none;
    plan p{};
    p.recs = static_cast<mask>(asked & ~known);
    if constexpr (with_services) {
      p.svc.recs = svc_asked & ~svc_known;
      p.svc.nsec = svc_nsec;
      // RFC 6763 12: a PTR answer carries the instance's SRV and TXT and the host's
      // addresses; an SRV answer the addresses.
      for (std::size_t s = 0; s < svc_.n; ++s)
        if (p.svc.recs & svc_bit(s, svc_ptr))
          p.svc.extra |= svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
      p.svc.extra &= ~svc_known; // the querier has them (RFC 6763 12)
    }
    if (asked == 0 && !want_nsec && svc_asked == 0 && svc_nsec == 0)
      co_return verdict::none;
    if (p.recs == 0 && !want_nsec && p.svc.empty()) {
      ++stats_.suppressed;
      co_return verdict::none;
    }
    p.nsec = p.recs == 0 && want_nsec;
    if (p.recs == 0 && want_nsec)
      ++stats_.nsec_answers;
    // The other family's records as additional data (6.2), with an answer of records only;
    // the addresses for a service answer (RFC 6763 12).
    p.extra = p.recs != 0 ? static_cast<mask>(all & ~asked) : mask{0};
    if constexpr (with_services)
      if (p.svc.recs & (svc_ptrs | svc_srvs))
        p.extra |= static_cast<mask>(all & ~p.recs);
    p.extra = static_cast<mask>(p.extra & ~known);
    const counts n = answer_counts(p);
    const bool legacy = from.port() != port;
    if (legacy) {
      ++stats_.legacy_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({h->id, dns::flag_qr | dns::flag_aa, 1, n.an, 0, n.ar});
        w.write_question(match.qname, match.type, dns::class_in);
        write_answer(w, p, false, 10);
      });
      co_return verdict::none;
    }
    // A truncated query's answer waits 400-500 ms for the rest of its known answers (7.2);
    // a query of several questions is answered after 20-120 ms (6.3), and so is one with a
    // shared record in its answer (6).
    bool shared = false;
    if constexpr (with_services)
      shared = (p.svc.recs & svc_shared) != 0;
    // A QU question gets a unicast answer only if the records were multicast within a
    // quarter of their TTL; otherwise the answer is multicast to refresh every cache (RFC
    // 6762 5.4).
    qu = qu && multicast_recently(fam, p, timers_->now());
    if (!probe && (truncated || h->qdcount > 1 || shared)) {
      const time::duration d =
          truncated ? random_between(time::milliseconds(400), time::milliseconds(500))
                    : random_between(time::milliseconds(20), time::milliseconds(120));
      ++stats_.deferred;
      defer(timers_->now() + d, fam, qu ? std::optional<endpoint>(from) : std::nullopt, p,
            from.address());
      co_return verdict::none;
    }
    if (qu) {
      ++stats_.answered_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
        write_answer(w, p, true, ~std::uint32_t{0});
      });
      co_return verdict::none;
    }
    // At most one multicast answer per record per second (RFC 6762 6), except for probes,
    // which are answered at once so the prober sees its name defended, but not within
    // 250 ms of the record's last multicast (6): the prober's next probe, 250 ms after this
    // one (8.1), gets the answer.
    co_await answer_multicast(timers_->now(), fam, p, probe);
    co_return verdict::none;
  }

  // Our service record a received known answer names (with at least half our TTL), or 0.
  svc_mask known_service(std::span<const std::byte> msg,
                         const dns::reader::record& rr) const noexcept {
    svc_mask k = 0;
    if constexpr (with_services) {
      if (rr.type == dns::type_ptr && rr.ttl >= service_ttl / 2) {
        dns::reader pr(msg);
        pr.seek(static_cast<std::size_t>(rr.rdata.data() - msg.data()));
        dns::name target;
        if (!pr.read_name(target))
          return 0;
        for (std::size_t s = 0; s < svc_.n; ++s) {
          const detail::service_entry& e = svc_.s[s];
          if (equal(rr.rname, e.type_name) && equal(target, e.instance))
            k |= svc_bit(s, svc_ptr);
          if (e.lists_type && equal(rr.rname, svc_.enumeration) && equal(target, e.type_name))
            k |= svc_bit(s, svc_enum);
        }
      } else if (rr.type == dns::type_srv || rr.type == dns::type_txt) {
        const std::uint32_t ours_ttl = rr.type == dns::type_srv ? cfg_.ttl : service_ttl;
        if (rr.ttl < ours_ttl / 2)
          return 0;
        for (std::size_t s = 0; s < svc_.n; ++s)
          if (equal(rr.rname, svc_.s[s].instance) && same_service_data(msg, rr, s))
            k |= svc_bit(s, rr.type == dns::type_srv ? svc_srv : svc_txt);
      }
    } else {
      (void)msg, (void)rr;
    }
    return k;
  }

  // The rate-limit kinds of the host part of an answer: its record types, or NSEC.
  static unsigned kinds_of(mask recs, bool nsec) noexcept {
    unsigned k = nsec && recs == 0 ? 1u << kind_nsec : 0u;
    k |= (recs & a_bit) ? 1u << kind_a : 0u;
    if constexpr (dual_stack)
      k |= (recs & aaaa_bits) ? 1u << kind_aaaa : 0u;
    return k;
  }
  void mark_multicast(unsigned fam, mask recs, bool nsec, const svc_plan& sp,
                      time::instant now) noexcept {
    const unsigned k = kinds_of(recs, nsec);
    for (unsigned i = 0; i < kinds; ++i)
      if (k & (1u << i))
        last_[fam][i] = now;
    if constexpr (with_services)
      for (unsigned b = 0; b < 4 * MaxServices; ++b)
        if (sp.recs & (svc_mask{1} << b))
          svc_.last[fam][b] = now;
    (void)sp;
  }
  // Every record of the answer was multicast on `fam` within a quarter of its TTL.
  [[nodiscard]] bool multicast_recently(unsigned fam, const plan& p,
                                        time::instant now) const noexcept {
    const unsigned k = kinds_of(p.recs, p.nsec);
    const auto recent = [&](time::instant last, std::uint32_t ttl) {
      return last != time::instant{} && now - last < time::seconds(ttl) / 4;
    };
    for (unsigned i = 0; i < kinds; ++i)
      if ((k & (1u << i)) && !recent(last_[fam][i], cfg_.ttl))
        return false;
    if constexpr (with_services)
      for (unsigned b = 0; b < 4 * MaxServices; ++b)
        if ((p.svc.recs & (svc_mask{1} << b)) &&
            !recent(svc_.last[fam][b], b % 4 == svc_srv ? cfg_.ttl : service_ttl))
          return false;
    return true;
  }

  vtr::task<void> answer_multicast(time::instant now, unsigned fam, plan p, bool probe) {
    { // drop the records multicast on this family within the last second (250 ms for a probe)
      const mask had = p.recs;
      const time::duration window = probe ? time::milliseconds(250) : time::seconds(1);
      const auto recent = [&](time::instant last) {
        return last != time::instant{} && now - last < window;
      };
      if (p.nsec && p.recs == 0 && recent(last_[fam][kind_nsec]))
        p.nsec = false;
      if ((p.recs & a_bit) && recent(last_[fam][kind_a]))
        p.recs &= static_cast<mask>(~a_bit);
      if constexpr (dual_stack)
        if ((p.recs & aaaa_bits) && recent(last_[fam][kind_aaaa]))
          p.recs &= static_cast<mask>(~aaaa_bits);
      if constexpr (with_services)
        for (unsigned b = 0; b < 4 * MaxServices; ++b)
          if ((p.svc.recs & (svc_mask{1} << b)) && recent(svc_.last[fam][b]))
            p.svc.recs &= ~(svc_mask{1} << b);
      // The other family's records went with the host answers they accompanied, unless a
      // service answer still needs the addresses.
      bool needs_addresses = false;
      if constexpr (with_services)
        needs_addresses = (p.svc.recs & (svc_ptrs | svc_srvs)) != 0;
      if (had != 0 && p.recs == 0 && !needs_addresses)
        p.extra = 0;
      if (p.empty()) {
        ++stats_.rate_limited;
        co_return;
      }
    }
    mark_multicast(fam, p.recs, p.nsec, p.svc, now);
    ++stats_.answered_multicast;
    const counts n = answer_counts(p);
    co_await emit(group_of(fam), [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
      write_answer(w, p, true, ~std::uint32_t{0});
    });
  }

  // One planned answer (a truncated, multi-question or shared-record query, or a TTL
  // refresh); a second plan merges into the first.
  struct deferred_answer {
    bool active = false;
    bool multicast = false; // else unicast to `to`
    std::uint8_t fams = 0;  // the families whose groups a multicast answer goes to
    plan p{};
    time::instant at{};
    endpoint to{};
    address_type querier{};
    bool one_querier = false; // the answer is for `querier` alone: its known answers apply
  };
  // `querier`: the host whose query planned the answer (none for a refresh).
  void defer(time::instant at, unsigned fam, std::optional<endpoint> unicast_to, const plan& p,
             std::optional<address_type> querier = std::nullopt) noexcept {
    if (deferred_.active) {
      deferred_.p.recs |= p.recs;
      deferred_.p.extra |= p.extra;
      deferred_.p.nsec = deferred_.p.nsec || p.nsec;
      if constexpr (with_services) {
        deferred_.p.svc.recs |= p.svc.recs;
        deferred_.p.svc.extra |= p.svc.extra;
        deferred_.p.svc.nsec |= p.svc.nsec;
      }
      deferred_.at = std::min(deferred_.at, at);
      deferred_.fams |= static_cast<std::uint8_t>(1u << fam);
      // Answers for two destinations become one multicast answer, which both see; and no
      // one querier's known answers may then take records out of it (7.2 applies to the
      // continuation of one query).
      if (!unicast_to || !(*unicast_to == deferred_.to))
        deferred_.multicast = true;
      if (!querier || !(*querier == deferred_.querier))
        deferred_.one_querier = false;
      return;
    }
    deferred_ = {true,
                 !unicast_to,
                 static_cast<std::uint8_t>(1u << fam),
                 p,
                 at,
                 unicast_to.value_or(endpoint{}),
                 querier.value_or(address_type{}),
                 querier.has_value()};
  }
  vtr::task<void> send_deferred(time::instant now) {
    deferred_answer d = deferred_;
    deferred_.active = false;
    plan p = d.p;
    const mask have = records_of(address_);
    p.recs &= have;
    p.extra = static_cast<mask>(p.extra & have & ~p.recs);
    if (p.recs != 0)
      p.nsec = false; // carried as additional data
    if constexpr (with_services) {
      p.svc.recs &= all_services();
      p.svc.extra &= all_services();
    }
    // Announcing, the names are ours as much as when serving (probing is done; 8.3): a
    // browse planned then is answered.
    if ((state_ != state::serving && state_ != state::announcing) || p.empty())
      co_return;
    if (d.multicast || !multicast_recently(family_of(d.to.address()), p, now)) { // 5.4
      for (unsigned f = 0; f < families; ++f)
        if (d.fams & (1u << f))
          co_await answer_multicast(now, f, p, false);
      co_return;
    }
    ++stats_.answered_unicast;
    const counts n = answer_counts(p);
    co_await emit(d.to, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
      write_answer(w, p, true, ~std::uint32_t{0});
    });
  }
  time::duration random_between(time::duration lo, time::duration hi) noexcept {
    return lo + time::microseconds(rng_.between(0, (hi - lo).count_us()));
  }

  enum class pending : std::uint8_t { none, probe, announce };

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  address_fn addr_fn_;
  void* addr_ctx_;
  config cfg_;
  random::generator rng_;
  char label_[64]{};
  dns::name name_{};
  unsigned rename_ = 0;
  address_set address_{};
  state state_ = state::waiting_address;
  [[no_unique_address]] Observer observer_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  [[no_unique_address]] v6_options v6_;
  io::cancel_source* wake_ = nullptr; // the current wait's source, for address_changed()
  unsigned step_ = 0;
  pending pending_ = pending::none;
  time::instant last_[families][kinds]{}; // the last multicast of each kind, per family
  time::instant last_qu_{}; // our last QU probe: unicast responses are taken until 2 s after
  deferred_answer deferred_{};
  std::byte nsec_bytes_[dns::max_name + 8]{};
  bool announced_ = false; // announced_name_/set_ may be in caches: goodbye due
  bool relink_ = false;    // link came back: probe and announce again
  std::uint8_t announced_fams_ = 0;
  dns::name announced_name_{};
  address_set announced_set_{};
  responder_stats stats_{};
  [[no_unique_address]] svc_storage svc_;
  svc_mask announced_services_ = 0;
  std::size_t conflict_service_ = 0;
};

} // namespace vtr::mdns
