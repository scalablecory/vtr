// mDNS responder (RFC 6762) for one host name's A record, generic over a datagram socket
// bound to port 5353 and joined to 224.0.0.251, and a timer service. Probes the name after
// a random delay (8.1), defers on a lost simultaneous-probe tie-break (8.2), renames when a
// response defends the name (name-2, name-3, ...), announces, and answers multicast, QU and
// legacy unicast queries with known-answer suppression and multicast rate limiting. Queries
// for other types of our name get an NSEC record (6.1). A conflicting response after
// probing sends the name back to probing (9). Records leave caches with goodbye packets
// (TTL 0, 10.1) on stop, rename and address change. The interface address is read through
// a callback, so it can change (DHCP) and the responder re-probes and re-announces.
#pragma once

#include <algorithm>
#include <optional>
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
inline constexpr std::uint16_t port = 5353;
inline constexpr std::uint16_t cache_flush = 0x8000, unicast_response = 0x8000;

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

using address_fn = io::ipv4_address (*)(void* ctx) noexcept;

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

// `Frames`: where the responder's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the responder.
template <io::datagram_socket Socket, io::timer_service Timers, class Observer = no_observer,
          class Frames = vtr::alloc::default_pool>
class responder {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, void* ctx, const config& c,
            Observer obs = {}, Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), addr_fn_(addr), addr_ctx_(ctx), cfg_(c), rng_(c.seed),
        observer_(obs), frames_(frames) {
    set_label(0);
    // Everything we send, unicast replies included, leaves with IP TTL 255 (RFC 6762 11),
    // so a receiver can tell it came from the local link. A socket without per-socket TTL
    // leaves it to its transport (multicast goes out with 255 on the native stack).
    if constexpr (requires { s.set_ttl(std::uint8_t{255}); })
      (void)s.set_ttl(std::uint8_t{255});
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
    while (!stop.requested()) {
      const io::ipv4_address a = addr_fn_(addr_ctx_);
      if (relink_ && a == address_ && !a.is_any()) {
        relink_ = false;
        ++stats_.reprobes;
        set_state(state::probing);
        step_ = 0;
        next = timers_->now() +
               time::microseconds(rng_.between(0, cfg_.max_initial_probe_delay.count_us()));
      }
      relink_ = false;
      if (a != address_) {
        // A new address replaces the old in caches through the cache-flush bit of the
        // announcements, so a goodbye is sent only when the address goes away (8.4).
        if (announced_ && a.is_any())
          co_await goodbye();
        announced_ = announced_ && !a.is_any();
        deferred_.active = false;
        address_ = a;
        set_state(a.is_any() ? state::waiting_address : state::probing);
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
      if (c.status->source.address() == address_ && c.status->source.port() == port &&
          !address_.is_any())
        continue; // our own multicast looped back (a local querier uses another port)
      switch (co_await handle(std::allocator_arg, frames, c.buffer.bytes(), c.status->source,
                              c.status->destination)) {
      case verdict::none:
        break;
      case verdict::rename: // a response defends the name while we probe it
        ++stats_.conflicts;
        if (announced_)
          co_await goodbye();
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
      co_await goodbye();
  }

private:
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

  std::span<const std::byte> rdata() const noexcept { return {addr_bytes_, 4}; }
  void refresh_rdata() noexcept { store_be32(addr_bytes_, address_.value); }

  // NSEC (RFC 6762 6.1, RFC 4034 4.1): next name is our own, and the type bitmap holds only
  // A (window 0, one byte, bit 1).
  std::span<const std::byte> nsec_rdata() noexcept {
    std::memcpy(nsec_bytes_, name_.bytes, name_.size);
    nsec_bytes_[name_.size] = std::byte{0};
    nsec_bytes_[name_.size + 1] = std::byte{1};
    nsec_bytes_[name_.size + 2] = std::byte{0x40};
    return {nsec_bytes_, name_.size + 3};
  }

  // TTL 0 for what we announced, so caches drop it within a second (RFC 6762 10.1). No
  // cache-flush bit: the goodbye is about our data only.
  vtr::task<void> goodbye() {
    announced_ = false;
    ++stats_.goodbyes;
    std::byte old[4];
    store_be32(old, announced_address_.value);
    co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
      w.write_record(announced_name_, dns::type_a, dns::class_in, 0, old);
    });
  }

  // A probe or announcement that did not go out (no free buffer, a failing socket) is not
  // counted as sent: its step is taken back, so the next action sends it again. Without
  // this the responder could claim its name having sent no probe (RFC 6762 8.1).
  vtr::task<void> send_pending() {
    refresh_rdata();
    if (pending_ == pending::probe) {
      if (step_ == 1)
        last_qu_ = timers_->now();
      const bool sent = co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
        w.write_header({0, 0, 1, 0, 1, 0});
        // QU on the first probe (RFC 6762 8.1).
        w.write_question(
            name_, dns::type_any,
            static_cast<std::uint16_t>(dns::class_in | (step_ == 1 ? unicast_response : 0)));
        w.write_record(name_, dns::type_a, dns::class_in, cfg_.ttl, rdata());
      });
      if (sent)
        ++stats_.probes;
      else
        --step_;
    } else if (pending_ == pending::announce) {
      const bool sent = co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
        w.write_record(name_, dns::type_a, dns::class_in | cache_flush, cfg_.ttl, rdata());
      });
      if (sent) {
        ++stats_.announcements;
        last_multicast_ = timers_->now();
        announced_ = true;
        announced_name_ = name_;
        announced_address_ = address_;
      } else {
        --step_;
      }
    }
    pending_ = pending::none;
  }

  // True if the message went out.
  template <class Fill>
  vtr::task<bool> emit(io::ipv4_endpoint to, Fill&& fill) {
    vtr::lease l = pool_->try_acquire();
    if (l.empty()) {
      ++stats_.send_failures;
      co_return false;
    }
    dns::writer w(l.spare());
    fill(w);
    if (!w.ok())
      co_return false;
    l.commit(static_cast<std::uint32_t>(w.size()));
    auto r = co_await sock_->send_to(std::move(l), to);
    if (!r.status) {
      ++stats_.send_failures;
      co_return false;
    }
    co_return true;
  }

  enum class verdict : std::uint8_t { none, rename, reprobe, defer };

  // Writes our answer: A (with NSEC as additional data) or, for other types, NSEC alone.
  void write_answer(dns::writer& w, bool a, std::uint16_t cls, std::uint32_t ttl) noexcept {
    if (a) {
      w.write_record(name_, dns::type_a, cls, ttl, rdata());
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
    } else {
      w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
    }
  }

  using handle_frames = vtr::alloc::single_instance_over<Frames>;

  // Processes one message and says what it means for our name. Its frame is run()'s
  // reused block.
  vtr::task<verdict> handle(std::allocator_arg_t, handle_frames&, std::span<const std::byte> msg,
                            io::ipv4_endpoint from, io::ipv4_address to) {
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
    const bool unicast = !to.is_any() && to != group;
    if (unicast && cfg_.on_link && !cfg_.on_link(addr_ctx_, from.address())) {
      ++stats_.ignored;
      co_return verdict::none;
    }
    if (h->is_response()) {
      // Responses come from port 5353 (6); unicast ones only answer our QU probe of the
      // last two seconds (6). Conflicts before our first probe are stale (8.1).
      if (from.port() != port || (unicast && (last_qu_ == time::instant{} ||
                                              timers_->now() - last_qu_ > time::seconds(2)))) {
        ++stats_.ignored;
        co_return verdict::none;
      }
      // Anyone else claiming our name with a different address (and a live TTL; a goodbye
      // is no claim) is a conflict: while probing it defends the name, so we rename; after
      // probing we probe again (RFC 6762 9).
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
        if (rr.type != dns::type_a || !equal(rr.rname, name_) || rr.ttl == 0 ||
            state_ == state::waiting_address || (state_ == state::probing && step_ == 0))
          continue;
        if (!(rr.rdata.size() == 4 && load_be32(rr.rdata.data()) == address_.value))
          co_return state_ == state::probing ? verdict::rename : verdict::reprobe;
        // Our own record from another responder with less than half its TTL: announce
        // it, so caches hold the true TTL (6.6).
        if (state_ == state::serving && rr.ttl < cfg_.ttl / 2) {
          ++stats_.refreshed;
          defer(timers_->now(), {group, port}, true, false);
        }
      }
      co_return verdict::none;
    }
    ++stats_.queries;
    bool want_a = false, want_nsec = false, qu = false, any_query = false;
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
      if (q.type == dns::type_a || q.type == dns::type_any) {
        want_a = true;
        any_query |= q.type == dns::type_any;
      } else {
        want_nsec = true; // a type we do not have (AAAA, TXT, ...)
      }
      qu |= (q.qclass & unicast_response) != 0;
      match = q;
    }
    // Known answers (and, for probes, the authority section's proposed records).
    const bool truncated = (h->flags & 0x0200) != 0; // more known answers follow (7.2)
    bool known = false, rival_probe = false;
    std::uint32_t rival = 0;
    for (unsigned i = 0; i < h->ancount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.type == dns::type_a && equal(rr.rname, name_) && rr.rdata.size() == 4 &&
          load_be32(rr.rdata.data()) == address_.value && rr.ttl >= cfg_.ttl / 2)
        known = true;
    }
    for (unsigned i = 0; i < h->nscount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.type == dns::type_a && equal(rr.rname, name_) && rr.rdata.size() == 4) {
        rival_probe = true;
        rival = load_be32(rr.rdata.data());
      }
    }
    // Known answers continuing a truncated query from the same host cancel our planned
    // answer (7.2); further truncated packets extend the wait (18.5).
    if (deferred_.active && from.address() == deferred_.querier) {
      if (known && deferred_.a) {
        deferred_.a = false;
        deferred_.nsec_only = false;
        deferred_.active = false;
        ++stats_.suppressed;
      } else if (truncated && h->qdcount == 0) {
        deferred_.at =
            timers_->now() + random_between(time::milliseconds(400), time::milliseconds(500));
      }
    }
    if (state_ == state::probing) {
      // Simultaneous probe tie-break (RFC 6762 8.2): the lexicographically later data wins;
      // the loser waits a second and probes again.
      co_return rival_probe&& any_query&& rival > address_.value ? verdict::defer : verdict::none;
    }
    if ((!want_a && !want_nsec) || state_ == state::waiting_address)
      co_return verdict::none;
    if (want_a && known && !want_nsec) {
      ++stats_.suppressed;
      co_return verdict::none;
    }
    refresh_rdata();
    const bool a = want_a && !known;
    if (!a)
      ++stats_.nsec_answers;
    const bool legacy = from.port() != port;
    if (legacy) {
      ++stats_.legacy_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header(
            {h->id, dns::flag_qr | dns::flag_aa, 1, 1, 0, static_cast<std::uint16_t>(a)});
        w.write_question(match.qname, match.type, dns::class_in);
        write_answer(w, a, dns::class_in, cfg_.ttl < 10 ? cfg_.ttl : 10);
      });
      co_return verdict::none;
    }
    // A truncated query's answer waits 400-500 ms for the rest of its known answers (7.2);
    // a query of several questions is answered after 20-120 ms (6.3).
    const bool probe = h->nscount > 0;
    // A QU question gets a unicast answer only if the record was multicast within a quarter
    // of its TTL; otherwise the answer is multicast to refresh every cache (RFC 6762 5.4).
    qu = qu && multicast_recently(a, timers_->now());
    if (!probe && (truncated || h->qdcount > 1)) {
      const time::duration d =
          truncated ? random_between(time::milliseconds(400), time::milliseconds(500))
                    : random_between(time::milliseconds(20), time::milliseconds(120));
      ++stats_.deferred;
      defer(timers_->now() + d, qu ? from : io::ipv4_endpoint{group, port}, a, !a);
      deferred_.querier = from.address();
      co_return verdict::none;
    }
    if (qu) {
      ++stats_.answered_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, static_cast<std::uint16_t>(a)});
        write_answer(w, a, dns::class_in | cache_flush, cfg_.ttl);
      });
      co_return verdict::none;
    }
    // At most one multicast answer per record per second (RFC 6762 6), except for probes,
    // which are answered at once so the prober sees its name defended.
    co_await answer_multicast(timers_->now(), a, probe);
    co_return verdict::none;
  }

  [[nodiscard]] bool multicast_recently(bool a, time::instant now) const noexcept {
    const time::instant last = a ? last_multicast_ : last_nsec_;
    return last != time::instant{} && now - last < time::seconds(cfg_.ttl) / 4;
  }

  vtr::task<void> answer_multicast(time::instant now, bool a, bool probe) {
    time::instant& last = a ? last_multicast_ : last_nsec_;
    if (!probe && last != time::instant{} && now - last < time::seconds(1)) {
      ++stats_.rate_limited;
      co_return;
    }
    last = now;
    ++stats_.answered_multicast;
    co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, static_cast<std::uint16_t>(a)});
      write_answer(w, a, dns::class_in | cache_flush, cfg_.ttl);
    });
  }

  // One planned answer (a truncated or multi-question query, or a TTL refresh); a second
  // plan merges into the first.
  struct deferred_answer {
    bool active = false;
    bool a = false, nsec_only = false;
    time::instant at{};
    io::ipv4_endpoint to{};
    io::ipv4_address querier{};
  };
  void defer(time::instant at, io::ipv4_endpoint to, bool a, bool nsec_only) noexcept {
    if (deferred_.active) {
      deferred_.a |= a;
      deferred_.nsec_only = deferred_.nsec_only && nsec_only;
      deferred_.at = std::min(deferred_.at, at);
      if (to.address() == group)
        deferred_.to = to;
      return;
    }
    deferred_ = {true, a, nsec_only, at, to, {}};
  }
  vtr::task<void> send_deferred(time::instant now) {
    deferred_answer d = deferred_;
    deferred_.active = false;
    if (state_ != state::serving || (!d.a && !d.nsec_only))
      co_return;
    refresh_rdata();
    if (d.to.address() == group || !multicast_recently(d.a, now)) { // RFC 6762 5.4
      co_await answer_multicast(now, d.a, false);
      co_return;
    }
    ++stats_.answered_unicast;
    co_await emit(d.to, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, static_cast<std::uint16_t>(d.a)});
      write_answer(w, d.a, dns::class_in | cache_flush, cfg_.ttl);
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
  io::ipv4_address address_{};
  std::byte addr_bytes_[4]{};
  state state_ = state::waiting_address;
  [[no_unique_address]] Observer observer_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* wake_ = nullptr; // the current wait's source, for address_changed()
  unsigned step_ = 0;
  pending pending_ = pending::none;
  time::instant last_multicast_{}, last_nsec_{};
  time::instant last_qu_{}; // our last QU probe: unicast responses are taken until 2 s after
  deferred_answer deferred_{};
  std::byte nsec_bytes_[dns::max_name + 4]{};
  bool announced_ = false; // announced_name_/address_ may be in caches: goodbye due
  bool relink_ = false;    // link came back: probe and announce again
  dns::name announced_name_{};
  io::ipv4_address announced_address_{};
  responder_stats stats_{};
};

} // namespace vtr::mdns
