// mDNS responder (RFC 6762) for one host name's address records, generic over a datagram
// socket bound to port 5353 and a timer service (decision 0044). Over an IPv4 socket joined
// to 224.0.0.251 it owns the name's A record; over a dual-stack IPv6 socket joined to
// ff02::fb and 224.0.0.251 (as a mapped address) it also owns an AAAA record for each of
// the interface's usable IPv6 addresses (up to max_ipv6_addresses). Probes the name after a
// random delay (8.1), defers on a lost simultaneous-probe tie-break (8.2), renames when a
// response defends the name (name-2, name-3, ...), announces, and answers multicast, QU and
// legacy unicast queries with known-answer suppression and multicast rate limiting. An
// answer for one address family carries the other's records as additional data (6.2).
// Queries for other types of our name get an NSEC record (6.1). A conflicting response
// after probing sends the name back to probing (9). Records leave caches with goodbye
// packets (TTL 0, 10.1) on stop, rename and loss of a family's addresses. The interface's
// addresses are read through callbacks, so they can change (DHCP, SLAAC) and the
// responder re-probes and re-announces.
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

struct config {
  // Keys the responder's generator for the random initial probe delay (RFC 6762 8.1) and
  // response delays. From the platform entropy source; no default.
  random::key seed;
  const char* hostname = "vtr"; // without ".local"
  std::uint32_t ttl = 120;      // RFC 6762 10: host address records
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
  std::uint64_t receive_errors = 0; // receives that failed (not by deadline or stop)
  std::uint64_t timer_failures = 0; // a deadline or wait that could not be armed
  std::uint64_t send_failures = 0;  // messages not sent: no free buffer, or the socket failed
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
} // namespace detail

// `Frames`: where the responder's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the responder.
template <io::datagram_socket Socket, io::timer_service Timers, class Observer = no_observer,
          class Frames = vtr::alloc::default_pool>
class responder {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using endpoint = typename Socket::endpoint_type;
  using address_type = typename endpoint::address_type;
  static constexpr bool dual_stack = std::is_same_v<endpoint, io::ipv6_endpoint>;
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
            co_await goodbye(gone);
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
          co_await goodbye(records_of(announced_set_));
        set_label(++rename_);
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() + cfg_.conflict_wait;
        break;
      case verdict::reprobe: // conflict after probing: probe the same name again (9)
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
      co_await goodbye(records_of(announced_set_));
  }

private:
  using address_set = std::conditional_t<dual_stack, detail::dual_addresses, detail::v4_addresses>;
  using v6_options = std::conditional_t<dual_stack, ipv6_options, detail::no_ipv6_options>;

  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, v6_options v6, void* ctx,
            const config& c, Observer obs, Frames& frames, int) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), addr_fn_(addr), addr_ctx_(ctx), cfg_(c), rng_(c.seed),
        observer_(obs), frames_(frames), v6_(v6) {
    set_label(0);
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

  // TTL 0 for the announced records in `gone`, so caches drop them within a second (RFC
  // 6762 10.1). No cache-flush bit: the goodbye is about our data only.
  vtr::task<void> goodbye(mask gone) {
    if (gone == records_of(announced_set_))
      announced_ = false;
    ++stats_.goodbyes;
    const address_set old = announced_set_;
    const dns::name old_name = announced_name_;
    auto fill = [&](dns::writer& w) {
      w.write_header(
          {0, dns::flag_qr | dns::flag_aa, 0, static_cast<std::uint16_t>(count(gone)), 0, 0});
      write_records(w, old_name, old, gone, dns::class_in, 0);
    };
    co_await emit_groups(announced_fams_, fill);
  }

  // A probe or announcement that did not go out (no free buffer, a failing socket) is not
  // counted as sent: its step is taken back, so the next action sends it again. Without
  // this the responder could claim its name having sent no probe (RFC 6762 8.1).
  vtr::task<void> send_pending() {
    const mask all = records_of(address_);
    const auto n = static_cast<std::uint16_t>(count(all));
    const unsigned fams = families_of(address_);
    if (pending_ == pending::probe) {
      if (step_ == 1)
        last_qu_ = timers_->now();
      auto fill = [&](dns::writer& w) {
        w.write_header({0, 0, 1, 0, n, 0});
        // QU on the first probe (RFC 6762 8.1); every record we propose in the authority
        // section, for the tie-break (8.2).
        w.write_question(
            name_, dns::type_any,
            static_cast<std::uint16_t>(dns::class_in | (step_ == 1 ? unicast_response : 0)));
        write_records(w, name_, address_, all, dns::class_in, cfg_.ttl);
      };
      if (co_await emit_groups(fams, fill))
        ++stats_.probes;
      else
        --step_;
    } else if (pending_ == pending::announce) {
      auto fill = [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n, 0, 0});
        write_records(w, name_, address_, all, dns::class_in | cache_flush, cfg_.ttl);
      };
      if (co_await emit_groups(fams, fill)) {
        ++stats_.announcements;
        const time::instant now = timers_->now();
        for (unsigned f = 0; f < families; ++f)
          if (fams & (1u << f))
            mark_multicast(f, all, now);
        announced_ = true;
        announced_name_ = name_;
        announced_set_ = address_;
        announced_fams_ = static_cast<std::uint8_t>(fams);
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

  enum class verdict : std::uint8_t { none, rename, reprobe, defer };

  // Our answer: the records of `recs` with NSEC and the records of `extra` (the other
  // family's, RFC 6762 6.2) as additional data, or, with `recs` empty, NSEC alone.
  struct counts {
    std::uint16_t an, ar;
  };
  static counts answer_counts(mask recs, mask extra) noexcept {
    if (recs == 0)
      return {1, 0};
    return {static_cast<std::uint16_t>(count(recs)), static_cast<std::uint16_t>(1 + count(extra))};
  }
  void write_answer(dns::writer& w, mask recs, mask extra, std::uint16_t cls,
                    std::uint32_t ttl) noexcept {
    if (recs != 0) {
      write_records(w, name_, address_, recs, cls, ttl);
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
      write_records(w, name_, address_, extra, cls, ttl);
    } else {
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
    }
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

  using handle_frames = vtr::alloc::single_instance_over<Frames>;

  // Processes one message and says what it means for our name. Its frame is run()'s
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
      // defends the name, so we rename; after probing we probe again (RFC 6762 9).
      for (unsigned i = 0; i < h->qdcount; ++i) {
        dns::reader::question q;
        if (!r.read_question(q))
          co_return verdict::none;
      }
      const unsigned records = h->ancount + h->nscount + h->arcount;
      for (unsigned i = 0; i < records; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (!equal(rr.rname, name_) || rr.ttl == 0 || state_ == state::waiting_address ||
            (state_ == state::probing && step_ == 0))
          continue;
        const std::optional<mask> mine = ours(rr);
        if (!mine)
          co_return state_ == state::probing ? verdict::rename : verdict::reprobe;
        // Our own record from another responder with less than half its TTL: announce
        // it, so caches hold the true TTL (6.6).
        if (*mine != 0 && state_ == state::serving && rr.ttl < cfg_.ttl / 2) {
          ++stats_.refreshed;
          defer(timers_->now(), fam, std::nullopt, *mine, 0, false);
        }
      }
      co_return verdict::none;
    }
    ++stats_.queries;
    const mask all = records_of(address_);
    mask asked = 0;
    bool want_nsec = false, qu = false, any_query = false;
    dns::reader::question match;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      if (!r.read_question(q)) {
        ++stats_.malformed;
        co_return verdict::none;
      }
      const auto cls = static_cast<std::uint16_t>(q.qclass & 0x7fff);
      if (!equal(q.qname, name_) || (cls != dns::class_in && cls != dns::class_any))
        continue;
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
      qu |= (q.qclass & unicast_response) != 0;
      match = q;
    }
    // Known answers (and, for probes, the authority section's proposed records).
    const bool truncated = (h->flags & 0x0200) != 0; // more known answers follow (7.2)
    mask known = 0;
    for (unsigned i = 0; i < h->ancount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (equal(rr.rname, name_) && rr.ttl >= cfg_.ttl / 2) {
        const std::optional<mask> m = ours(rr);
        if (m)
          known |= *m;
      }
    }
    std::array<proposed, max_rival_records> rivals{};
    std::size_t nrival = 0;
    for (unsigned i = 0; i < h->nscount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      const bool address = (rr.type == dns::type_a && rr.rdata.size() == 4) ||
                           (rr.type == dns::type_aaaa && rr.rdata.size() == 16);
      if (address && equal(rr.rname, name_) && nrival < rivals.size()) {
        rivals[nrival].type = rr.type;
        rivals[nrival].size = static_cast<std::uint8_t>(rr.rdata.size());
        std::memcpy(rivals[nrival].data, rr.rdata.data(), rr.rdata.size());
        ++nrival;
      }
    }
    // Known answers continuing a truncated query from the same host take records out of
    // our planned answer, and cancel it when none is left (7.2); further truncated packets
    // extend the wait (18.5).
    if (deferred_.active && from.address() == deferred_.querier) {
      if ((known & deferred_.recs) != 0) {
        deferred_.recs &= static_cast<mask>(~known);
        if (deferred_.recs == 0) {
          deferred_.nsec = false;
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
      co_return nrival > 0 && any_query&& rival_wins({rivals.data(), nrival}) ? verdict::defer
                                                                              : verdict::none;
    }
    if ((asked == 0 && !want_nsec) || state_ == state::waiting_address)
      co_return verdict::none;
    const auto recs = static_cast<mask>(asked & ~known);
    if (recs == 0 && !want_nsec) {
      ++stats_.suppressed;
      co_return verdict::none;
    }
    if (recs == 0)
      ++stats_.nsec_answers;
    // The other family's records as additional data (6.2), with an answer of records only.
    const mask extra = recs != 0 ? static_cast<mask>(all & ~asked) : mask{0};
    const counts n = answer_counts(recs, extra);
    const bool legacy = from.port() != port;
    if (legacy) {
      ++stats_.legacy_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({h->id, dns::flag_qr | dns::flag_aa, 1, n.an, 0, n.ar});
        w.write_question(match.qname, match.type, dns::class_in);
        write_answer(w, recs, extra, dns::class_in, cfg_.ttl < 10 ? cfg_.ttl : 10);
      });
      co_return verdict::none;
    }
    // A truncated query's answer waits 400-500 ms for the rest of its known answers (7.2);
    // a query of several questions is answered after 20-120 ms (6.3).
    const bool probe = h->nscount > 0;
    // A QU question gets a unicast answer only if the records were multicast within a
    // quarter of their TTL; otherwise the answer is multicast to refresh every cache (RFC
    // 6762 5.4).
    qu = qu && multicast_recently(fam, recs, timers_->now());
    if (!probe && (truncated || h->qdcount > 1)) {
      const time::duration d =
          truncated ? random_between(time::milliseconds(400), time::milliseconds(500))
                    : random_between(time::milliseconds(20), time::milliseconds(120));
      ++stats_.deferred;
      defer(timers_->now() + d, fam, qu ? std::optional<endpoint>(from) : std::nullopt, recs, extra,
            recs == 0);
      deferred_.querier = from.address();
      co_return verdict::none;
    }
    if (qu) {
      ++stats_.answered_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
        write_answer(w, recs, extra, dns::class_in | cache_flush, cfg_.ttl);
      });
      co_return verdict::none;
    }
    // At most one multicast answer per record per second (RFC 6762 6), except for probes,
    // which are answered at once so the prober sees its name defended.
    co_await answer_multicast(timers_->now(), fam, recs, extra, probe);
    co_return verdict::none;
  }

  // The rate-limit kinds of an answer: its record types, or NSEC for an NSEC-only one.
  static unsigned kinds_of(mask recs) noexcept {
    if (recs == 0)
      return 1u << kind_nsec;
    unsigned k = (recs & a_bit) ? 1u << kind_a : 0u;
    if constexpr (dual_stack)
      k |= (recs & aaaa_bits) ? 1u << kind_aaaa : 0u;
    return k;
  }
  void mark_multicast(unsigned fam, mask recs, time::instant now) noexcept {
    const unsigned k = kinds_of(recs);
    for (unsigned i = 0; i < kinds; ++i)
      if (k & (1u << i))
        last_[fam][i] = now;
  }
  // Every kind of the answer was multicast on `fam` within a quarter of the TTL.
  [[nodiscard]] bool multicast_recently(unsigned fam, mask recs, time::instant now) const noexcept {
    const unsigned k = kinds_of(recs);
    for (unsigned i = 0; i < kinds; ++i) {
      const time::instant last = last_[fam][i];
      if ((k & (1u << i)) && !(last != time::instant{} && now - last < time::seconds(cfg_.ttl) / 4))
        return false;
    }
    return true;
  }

  vtr::task<void> answer_multicast(time::instant now, unsigned fam, mask recs, mask extra,
                                   bool probe) {
    if (!probe) { // drop the kinds multicast on this family within the last second
      const auto recent = [&](unsigned k) {
        const time::instant last = last_[fam][k];
        return last != time::instant{} && now - last < time::seconds(1);
      };
      if (recs == 0) {
        if (recent(kind_nsec)) {
          ++stats_.rate_limited;
          co_return;
        }
      } else {
        if ((recs & a_bit) && recent(kind_a))
          recs &= static_cast<mask>(~a_bit);
        if constexpr (dual_stack)
          if ((recs & aaaa_bits) && recent(kind_aaaa))
            recs &= static_cast<mask>(~aaaa_bits);
        if (recs == 0) {
          ++stats_.rate_limited;
          co_return;
        }
      }
    }
    mark_multicast(fam, recs, now);
    ++stats_.answered_multicast;
    const counts n = answer_counts(recs, extra);
    co_await emit(group_of(fam), [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
      write_answer(w, recs, extra, dns::class_in | cache_flush, cfg_.ttl);
    });
  }

  // One planned answer (a truncated or multi-question query, or a TTL refresh); a second
  // plan merges into the first.
  struct deferred_answer {
    bool active = false;
    bool multicast = false; // else unicast to `to`
    bool nsec = false;      // an NSEC-only answer
    std::uint8_t fams = 0;  // the families whose groups a multicast answer goes to
    mask recs = 0, extra = 0;
    time::instant at{};
    endpoint to{};
    address_type querier{};
  };
  void defer(time::instant at, unsigned fam, std::optional<endpoint> unicast_to, mask recs,
             mask extra, bool nsec) noexcept {
    if (deferred_.active) {
      deferred_.recs |= recs;
      deferred_.extra |= extra;
      deferred_.nsec = deferred_.nsec && nsec;
      deferred_.at = std::min(deferred_.at, at);
      deferred_.fams |= static_cast<std::uint8_t>(1u << fam);
      if (!unicast_to)
        deferred_.multicast = true;
      return;
    }
    deferred_ = {true, !unicast_to, nsec, static_cast<std::uint8_t>(1u << fam),
                 recs, extra,       at,   unicast_to.value_or(endpoint{}),
                 {}};
  }
  vtr::task<void> send_deferred(time::instant now) {
    deferred_answer d = deferred_;
    deferred_.active = false;
    const auto recs = static_cast<mask>(d.recs & records_of(address_));
    if (state_ != state::serving || (recs == 0 && !d.nsec))
      co_return;
    const auto extra = static_cast<mask>(recs != 0 ? d.extra & ~recs & records_of(address_) : 0);
    if (d.multicast || !multicast_recently(family_of(d.to.address()), recs, now)) { // 5.4
      for (unsigned f = 0; f < families; ++f)
        if (d.fams & (1u << f))
          co_await answer_multicast(now, f, recs, extra, false);
      co_return;
    }
    ++stats_.answered_unicast;
    const counts n = answer_counts(recs, extra);
    co_await emit(d.to, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
      write_answer(w, recs, extra, dns::class_in | cache_flush, cfg_.ttl);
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
  std::byte nsec_bytes_[dns::max_name + 7]{};
  bool announced_ = false; // announced_name_/set_ may be in caches: goodbye due
  bool relink_ = false;    // link came back: probe and announce again
  std::uint8_t announced_fams_ = 0;
  dns::name announced_name_{};
  address_set announced_set_{};
  responder_stats stats_{};
};

} // namespace vtr::mdns
