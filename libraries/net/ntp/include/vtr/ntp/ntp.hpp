// SNTP (RFC 4330 behaviour over the NTPv4 wire format of RFC 5905): the 48-byte header
// codec, a client that measures a server's offset and delay, and a server that answers
// with rate limiting and kiss-o'-death. Generic over any io::datagram_socket (bound to port
// 123 for the server), any io::timer_service, and a TAI clock the composition provides;
// sans-I/O cores (judge_reply, server::respond) carry the protocol, the coroutines only
// move datagrams. Neither sets a clock: the client reports samples for the composition to
// apply. Full NTP (clock filtering, selection, discipline) is phase 13.
//
// Time is timebase's (decision 0032): TAI as an exact Q64.64 `timebase::instant`. NTP
// timestamps count UTC, so conversions go through a `timebase::leap_table`: during an
// inserted second they repeat 23:59:59, as NTP does. A timestamp's era comes from
// `timebase::unwrap` about a recent time (the client's own clock), not RFC 4330 3's
// high-bit rule; offsets and delays are exact durations.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>

namespace vtr::ntp {

using timebase::duration;
using timebase::instant;
using timebase::leap_table;

inline constexpr std::uint16_t port = 123;
inline constexpr std::size_t packet_size = 48; // the header; extension fields and a MAC may follow

// A 64-bit NTP timestamp: UTC seconds since 1900 modulo 2^32 (the era is not sent) and a
// 32-bit binary fraction.
struct timestamp {
  std::uint32_t seconds = 0, fraction = 0;
  [[nodiscard]] constexpr std::uint64_t raw() const noexcept {
    return std::uint64_t{seconds} << 32 | fraction;
  }
  [[nodiscard]] constexpr bool zero() const noexcept { return raw() == 0; }
  friend constexpr bool operator==(timestamp, timestamp) noexcept = default;
  static constexpr timestamp from_raw(std::uint64_t r) noexcept {
    return {static_cast<std::uint32_t>(r >> 32), static_cast<std::uint32_t>(r)};
  }
};

// NTP seconds of 1970-01-01 00:00:00 UTC.
inline constexpr std::int64_t unix_epoch = 2'208'988'800;

// A TAI instant as an NTP timestamp (rounded to the nearest 2^-32 s); nullopt before 1972,
// where the leap table has no UTC.
constexpr std::optional<timestamp> to_timestamp(instant t, const leap_table& leaps) noexcept {
  const auto u = leaps.to_utc(t);
  if (!u)
    return std::nullopt;
  const timebase::q64 v =
      (timebase::q64(u->posix + unix_epoch) << 64) + timebase::q64(wide::UInt<128>(u->fraction));
  const auto fixed = timebase::to_binary_fixed<32>(v);
  return timestamp::from_raw(fixed.u.low64()); // modulo 2^64: the era is dropped
}

// An NTP timestamp as a TAI instant, its era the one nearest `pivot` (a recent time: within
// 68 years). nullopt when the pivot or the result is before 1972.
constexpr std::optional<instant> to_instant(timestamp ts, instant pivot,
                                            const leap_table& leaps) noexcept {
  const auto p = leaps.to_utc(pivot);
  if (!p)
    return std::nullopt;
  const std::int64_t s = timebase::unwrap(ts.seconds, 32, p->posix + unix_epoch);
  const auto t =
      leaps.to_tai(timebase::utc_time{s - unix_epoch, std::uint64_t{ts.fraction} << 32, false});
  if (!t)
    return std::nullopt;
  return *t;
}

// A duration in NTP's short format (16.16 s), saturating at 0 and the largest value.
constexpr std::uint32_t to_short(duration d) noexcept {
  const auto f = timebase::to_binary_fixed<16>(d.v);
  if (f < timebase::q64(0))
    return 0;
  if (f > timebase::q64(std::int64_t{0xffff'ffff}))
    return 0xffff'ffffu;
  return static_cast<std::uint32_t>(f.u.low64());
}
constexpr duration from_short(std::uint32_t s) noexcept {
  return duration::from_q64(timebase::from_binary_fixed<16>(timebase::q64(std::int64_t{s})));
}

enum class mode : std::uint8_t { client = 3, server = 4, broadcast = 5 };

// Kiss codes (RFC 5905 7.4), carried as the reference ID.
constexpr std::uint32_t code(const char (&c)[5]) noexcept {
  return std::uint32_t{static_cast<unsigned char>(c[0])} << 24 |
         std::uint32_t{static_cast<unsigned char>(c[1])} << 16 |
         std::uint32_t{static_cast<unsigned char>(c[2])} << 8 | static_cast<unsigned char>(c[3]);
}
inline constexpr std::uint32_t rate_code = code("RATE"), deny_code = code("DENY"),
                               rstr_code = code("RSTR");

struct packet {
  std::uint8_t leap = 0; // 1: a second is inserted at the end of the day, 2: deleted,
                         // 3: the clock is not synchronized
  std::uint8_t version = 4;
  std::uint8_t mode = 3;
  std::uint8_t stratum = 0; // 0 in a server reply: kiss-o'-death
  std::int8_t poll = 0, precision = 0;
  std::uint32_t root_delay = 0, root_dispersion = 0; // short format, 16.16 s
  std::uint32_t reference_id = 0;
  timestamp reference{}, origin{}, receive{}, transmit{};
};

namespace detail {
constexpr std::uint32_t load32(const std::byte* p) noexcept {
  return std::uint32_t{std::to_integer<std::uint8_t>(p[0])} << 24 |
         std::uint32_t{std::to_integer<std::uint8_t>(p[1])} << 16 |
         std::uint32_t{std::to_integer<std::uint8_t>(p[2])} << 8 |
         std::to_integer<std::uint8_t>(p[3]);
}
constexpr void store32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 24);
  p[1] = static_cast<std::byte>(v >> 16);
  p[2] = static_cast<std::byte>(v >> 8);
  p[3] = static_cast<std::byte>(v);
}
} // namespace detail

// The header into `out`: packet_size bytes, or 0 when `out` is shorter.
constexpr std::size_t encode(const packet& p, std::span<std::byte> out) noexcept {
  if (out.size() < packet_size)
    return 0;
  out[0] = static_cast<std::byte>((p.leap & 3) << 6 | (p.version & 7) << 3 | (p.mode & 7));
  out[1] = static_cast<std::byte>(p.stratum);
  out[2] = static_cast<std::byte>(p.poll);
  out[3] = static_cast<std::byte>(p.precision);
  detail::store32(&out[4], p.root_delay);
  detail::store32(&out[8], p.root_dispersion);
  detail::store32(&out[12], p.reference_id);
  std::size_t at = 16;
  for (const timestamp& t : {p.reference, p.origin, p.receive, p.transmit}) {
    detail::store32(&out[at], t.seconds);
    detail::store32(&out[at + 4], t.fraction);
    at += 8;
  }
  return packet_size;
}

// The header of a datagram; nullopt when shorter than one. What follows it (extension
// fields, a MAC) is ignored: SNTP does not use them.
constexpr std::optional<packet> decode(std::span<const std::byte> in) noexcept {
  if (in.size() < packet_size)
    return std::nullopt;
  packet p;
  const auto b0 = std::to_integer<std::uint8_t>(in[0]);
  p.leap = static_cast<std::uint8_t>(b0 >> 6);
  p.version = static_cast<std::uint8_t>((b0 >> 3) & 7);
  p.mode = static_cast<std::uint8_t>(b0 & 7);
  p.stratum = std::to_integer<std::uint8_t>(in[1]);
  p.poll = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(in[2]));
  p.precision = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(in[3]));
  p.root_delay = detail::load32(&in[4]);
  p.root_dispersion = detail::load32(&in[8]);
  p.reference_id = detail::load32(&in[12]);
  std::size_t at = 16;
  for (timestamp* t : {&p.reference, &p.origin, &p.receive, &p.transmit}) {
    *t = {detail::load32(&in[at]), detail::load32(&in[at + 4])};
    at += 8;
  }
  return p;
}

// The composition's clock: TAI now (a host converts its UTC clock with its leap table).
template <class C>
concept tai_clock = requires(C& c) {
  { c.tai_now() } -> std::same_as<instant>;
};

// --- client ----------------------------------------------------------------------------

struct client_config {
  // Keys the generator of the transmit timestamps sent (random, so a reply must echo one
  // only the client knows; RFC 9109's data minimization too). From the platform entropy
  // source; no default, so a composition that forgets it does not compile.
  random::key seed;
  time::duration timeout = time::seconds(5); // per attempt
  unsigned attempts = 3;                     // per query
  // run(): the interval between queries. RFC 4330 10: never under 15 s (raised to it).
  time::duration poll_interval = time::seconds(64);
  // run(): the longest interval after RATE kisses double it.
  time::duration max_poll_interval = time::seconds(131072); // RFC 5905 MAXPOLL, 36 h
  vtr::frame_resource* frames = nullptr;
};
inline constexpr time::duration min_poll_interval = time::seconds(15);

// One measurement (RFC 4330 5): offset = ((T2 - T1) + (T3 - T4)) / 2 (add it to the local
// clock to match the server), delay = (T4 - T1) - (T3 - T2), both exact.
struct sample {
  duration offset{}, delay{};
  instant server_time{}; // T3, the server's transmit time
  std::uint8_t stratum = 0;
  std::uint8_t leap = 0; // the server's leap indicator (0, 1 or 2)
};

enum class query_error : std::uint8_t {
  timeout,        // no acceptable reply in any attempt
  kiss_rate,      // the server asks for fewer queries (run() backs off)
  kiss_deny,      // the server refuses this client: stop using it
  kiss_restrict,  // likewise (RSTR)
  kiss_other,     // another kiss code: this query ends
  unsynchronized, // the server's clock is not synchronized (leap 3, or stratum 16 and up)
  no_time,        // our own clock is before 1972 (no UTC to send or compare)
  no_buffer,      // the pool was empty for every attempt
  io,             // the socket failed for every attempt
  canceled,
  no_timer, // a deadline or pause could not be armed (the timer heap full): nothing sent
};

struct client_stats {
  std::uint64_t queries = 0, sent = 0, accepted = 0, kisses = 0, timeouts = 0;
  std::uint64_t ignored = 0;        // replies that did not match (source, nonce) or made no sense
  std::uint64_t unsynchronized = 0; // replies from an unsynchronized server
  std::uint64_t no_buffer = 0, socket_errors = 0, timer_failures = 0;
};

// What a reply means for the query that sent `nonce` at `t1` and saw the reply at `t4`.
struct verdict {
  enum kind : std::uint8_t { ignore, accepted, kiss, unsynchronized } what = ignore;
  sample s{};
  std::uint32_t kiss_code = 0;
};

constexpr verdict judge_reply(const packet& r, timestamp nonce, instant t1, instant t4,
                              const leap_table& leaps) noexcept {
  verdict v;
  // RFC 4330 5: a server reply to this request (anything else is stale, spoofed or not
  // for us).
  if (r.mode != static_cast<std::uint8_t>(mode::server) || r.version < 3 || r.version > 4 ||
      r.origin != nonce)
    return v;
  if (r.stratum == 0) { // kiss-o'-death: the reference ID is the code
    v.what = verdict::kiss;
    v.kiss_code = r.reference_id;
    return v;
  }
  if (r.leap == 3 || r.stratum >= 16) {
    v.what = verdict::unsynchronized;
    return v;
  }
  if (r.transmit.zero() || r.receive.zero())
    return v;
  // During an inserted leap second (announced by leap 1) the server sends 23:59:59 twice
  // (RFC 5905 has no 23:59:60): a timestamp in that second is one of two instants a second
  // apart, so the reply is dropped and the next attempt asks again.
  if (r.leap == 1 && (r.receive.seconds % 86400 == 86399 || r.transmit.seconds % 86400 == 86399))
    return v;
  // RFC 5905 MAXDISP: a root delay or dispersion of 16 s or more is no time to use.
  if (r.root_delay >= (16u << 16) || r.root_dispersion >= (16u << 16))
    return v;
  const auto t2 = to_instant(r.receive, t1, leaps), t3 = to_instant(r.transmit, t1, leaps);
  if (!t2 || !t3 || *t3 < *t2 || t4 < t1) // sent before received, or our clock ran back
    return v;
  const duration rtt = (t4 - t1) - (*t3 - *t2);
  v.s.delay = rtt < duration{} ? duration{} : rtt; // processing longer than the round trip: skew
  v.s.offset = duration::from_q64(((*t2 - t1) + (*t3 - t4)).v >> 1);
  v.s.server_time = *t3;
  v.s.stratum = r.stratum;
  v.s.leap = r.leap;
  v.what = verdict::accepted;
  return v;
}

template <io::datagram_socket Socket, io::timer_service Timers, tai_clock Clock>
class client {
public:
  using endpoint = typename Socket::endpoint_type;

  client(Socket& s, Timers& t, Clock& c, const leap_table& leaps, buffer_pool& pool,
         const client_config& cfg, client_stats& stats) noexcept
      : sock_(&s), timers_(&t), clock_(&c), leaps_(&leaps), pool_(&pool), cfg_(&cfg),
        stats_(&stats), rng_(cfg.seed) {}

  [[nodiscard]] vtr::frame_resource* coroutine_frame_resource() const noexcept {
    return cfg_->frames;
  }

  // One exchange with `server`, up to `attempts` tries of `timeout` each: the sample, or
  // why there is none. Replies that do not match the request in flight are ignored.
  vtr::task<std::expected<sample, query_error>> query(endpoint server, io::cancel_token stop = {}) {
    ++stats_->queries;
    query_error last = query_error::timeout;
    for (unsigned attempt = 0; attempt < cfg_->attempts; ++attempt) {
      if (stop.requested())
        co_return std::unexpected(query_error::canceled);
      const time::instant until = timers_->now() + cfg_->timeout;
      if (!leaps_->to_utc(clock_->tai_now()))
        co_return std::unexpected(query_error::no_time);
      // The attempt's deadline first: without it nothing would bound the receive, so
      // nothing is sent (attempts x timeout bounds a query, or it ends here).
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      if (!dl.active()) {
        ++stats_->timer_failures;
        co_return std::unexpected(query_error::no_timer);
      }
      vtr::lease out = pool_->try_acquire();
      if (out.empty()) { // not a timeout: the attempt's time is waited out, not spun on
        ++stats_->no_buffer;
        last = query_error::no_buffer;
        co_await wait_out(until, src.token());
        continue;
      }
      packet rq;
      rq.version = 4;
      rq.mode = static_cast<std::uint8_t>(mode::client);
      const timestamp nonce = timestamp::from_raw(rng_.next() | 1); // never zero
      rq.transmit = nonce;
      out.commit(static_cast<std::uint32_t>(encode(rq, out.spare())));
      const instant t1 = clock_->tai_now();
      auto sent = co_await sock_->send_to(std::move(out), server);
      if (!sent.status) {
        ++stats_->socket_errors;
        last = query_error::io;
        co_await wait_out(until, src.token());
        continue;
      }
      ++stats_->sent;
      auto r = co_await receive(server, nonce, t1, until, src.token());
      if (r.what == verdict::accepted) {
        ++stats_->accepted;
        co_return r.s;
      }
      if (r.what == verdict::kiss) {
        ++stats_->kisses;
        co_return std::unexpected(r.kiss_code == rate_code   ? query_error::kiss_rate
                                  : r.kiss_code == deny_code ? query_error::kiss_deny
                                  : r.kiss_code == rstr_code ? query_error::kiss_restrict
                                                             : query_error::kiss_other);
      }
      if (r.what == verdict::unsynchronized) {
        ++stats_->unsynchronized;
        co_return std::unexpected(query_error::unsynchronized);
      }
      if (stop.requested()) // canceled by the caller, not timed out
        co_return std::unexpected(query_error::canceled);
      if (receive_failed_ != 0)
        last = receive_failed_ == 1 ? query_error::no_buffer : query_error::io;
      else
        ++stats_->timeouts;
    }
    co_return std::unexpected(stop.requested() ? query_error::canceled : last);
  }

  // Queries `server` every poll interval (at least 15 s) until stopped or refused: each
  // sample goes to `on_sample`. DENY and RSTR end it (the server must not be asked again;
  // the caller switches to an alternate, RFC 4330 10.8). The interval doubles, up to
  // max_poll_interval, when the server does not answer or sends another kiss (RFC 4330
  // 10.2 and 8: exponential backoff with no alternate), and returns to the configured
  // one after a reply; a RATE kiss doubles it for good (the floor it returns to).
  // Local failures (no buffer, a socket error) retry at the current interval. A pause
  // between queries that cannot be timed (the timer heap full) ends it with no_timer:
  // querying again at once would break the 15 s floor. Returns why it ended.
  vtr::task<query_error> run(endpoint server, void (*on_sample)(void* ctx, const sample&) noexcept,
                             void* ctx, io::cancel_token stop) {
    time::duration floor =
        cfg_->poll_interval < min_poll_interval ? min_poll_interval : cfg_->poll_interval;
    time::duration interval = floor;
    const auto doubled = [&](time::duration d) {
      return d * 2 > cfg_->max_poll_interval ? cfg_->max_poll_interval : d * 2;
    };
    for (;;) {
      const time::instant started = timers_->now();
      auto r = co_await query(server, stop);
      if (r) {
        on_sample(ctx, *r);
        interval = floor;
      } else if (r.error() == query_error::kiss_deny || r.error() == query_error::kiss_restrict ||
                 r.error() == query_error::canceled || r.error() == query_error::no_timer) {
        co_return r.error();
      } else if (r.error() == query_error::kiss_rate) {
        floor = doubled(interval > floor ? interval : floor);
        interval = floor;
      } else if (r.error() == query_error::timeout || r.error() == query_error::kiss_other) {
        interval = doubled(interval);
      }
      // From this query's start, with the interval as the reply left it: a RATE kiss
      // lengthens the pause that follows it, not the one after.
      if (!co_await io::pause_until(*timers_, started + interval, stop)) {
        if (stop.requested())
          co_return query_error::canceled;
        ++stats_->timer_failures;
        co_return query_error::no_timer;
      }
    }
  }

private:
  // Receives until a reply for `nonce`, or until `attempt` is canceled (at `until` by the
  // query's deadline, or by its stop). A failed receive (no buffer, a socket error) waits
  // out the attempt instead of retrying at once.
  vtr::task<verdict> receive(endpoint server, timestamp nonce, instant t1, time::instant until,
                             io::cancel_token attempt) {
    receive_failed_ = 0;
    while (!attempt.requested() && timers_->now() < until) {
      vtr::lease in = pool_->try_acquire();
      if (in.empty()) {
        ++stats_->no_buffer;
        receive_failed_ = 1;
        co_await wait_out(until, attempt);
        co_return verdict{};
      }
      auto c = co_await sock_->receive_from(std::move(in), attempt);
      if (!c.status) {
        if (c.status.error() != io::error::canceled) {
          ++stats_->socket_errors;
          receive_failed_ = 2;
          co_await wait_out(until, attempt);
        }
        co_return verdict{};
      }
      const instant t4 = clock_->tai_now();
      auto p = decode(c.buffer.bytes());
      if (p && c.status->source == server) {
        auto v = judge_reply(*p, nonce, t1, t4, *leaps_);
        if (v.what != verdict::ignore)
          co_return v;
      }
      ++stats_->ignored;
    }
    co_return verdict{};
  }
  vtr::task<void> wait_out(time::instant until, io::cancel_token stop) {
    if (!co_await io::pause_until(*timers_, until, stop) && !stop.requested())
      ++stats_->timer_failures;
  }

  Socket* sock_;
  Timers* timers_;
  Clock* clock_;
  const leap_table* leaps_;
  buffer_pool* pool_;
  const client_config* cfg_;
  client_stats* stats_;
  random::generator rng_;
  std::uint8_t receive_failed_ = 0; // 1: no buffer, 2: a socket error
};

// --- server ----------------------------------------------------------------------------

// What the server's clock says of itself, for its replies (RFC 5905 7.3).
struct server_status {
  bool synchronized = false; // false: replies say leap 3, stratum 16
  std::uint8_t stratum = 1;
  std::int8_t precision = -20; // log2 seconds: about a microsecond
  duration root_delay{}, root_dispersion{};
  std::uint32_t reference_id = 0;
  instant reference{}; // when the clock was last set or corrected (0: never)
};

template <class C>
concept server_clock = tai_clock<C> && requires(C& c) {
  { c.status() } -> std::convertible_to<server_status>;
};

struct server_config {
  // Keys the hash of client addresses into the rate table, so clients cannot aim
  // collisions at each other. From the platform entropy source; no default.
  random::key seed;
  // Each client: on average one reply per `min_interval`, bursts of `burst` (RFC 5905 9.2's
  // rate management; RFC 8633 3.4 asks servers to limit and kiss).
  time::duration min_interval = time::seconds(2);
  unsigned burst = 8;
  // Over its limit, a client gets one RATE kiss per `kiss_interval`; other requests are
  // dropped (so the server cannot be used to amplify).
  time::duration kiss_interval = time::seconds(10);
  vtr::frame_resource* frames = nullptr;
};

struct server_stats {
  std::uint64_t requests = 0, replies = 0, kisses = 0, limited = 0;
  std::uint64_t dropped = 0;   // not a client request, malformed, or over the limit
  std::uint64_t evictions = 0; // a client's rate slot taken by another's
  std::uint64_t no_time = 0;   // our clock before 1972: no reply
  std::uint64_t no_buffer = 0, socket_errors = 0, timer_failures = 0;
};

// The server's sans-I/O core: requests in, replies out, with the rate table. `Clients`
// slots, direct-mapped by a keyed hash of the address: a client whose slot another takes
// starts afresh (counted in `evictions`).
template <io::endpoint Endpoint, server_clock Clock, std::size_t Clients = 64>
class responder {
  static_assert(Clients > 0 && std::has_single_bit(Clients), "a power of two");

public:
  using endpoint = Endpoint;

  responder(Clock& c, const leap_table& leaps, const server_config& cfg,
            server_stats& stats) noexcept
      : clock_(&c), leaps_(&leaps), cfg_(&cfg), stats_(&stats) {}

  // The reply to datagram `in` from `from`, received at `received` and answered at `now`
  // (TAI), into `out`: its size, or 0 for no reply (not a client request, over the client's
  // limit with its kiss spent, or no UTC to give).
  std::size_t respond(std::span<const std::byte> in, const endpoint& from, instant received,
                      instant now, std::span<std::byte> out) noexcept {
    ++stats_->requests;
    const auto rq = decode(in);
    // Only client requests (mode 3), versions 1 to 4, from a real port. Never a reply to a
    // reply: two servers must not answer each other forever.
    if (!rq || rq->mode != static_cast<std::uint8_t>(mode::client) || rq->version < 1 ||
        rq->version > 4 || from.port() == 0 || group_source(from.address())) {
      ++stats_->dropped;
      return 0;
    }
    const auto t2 = to_timestamp(received, *leaps_);
    const auto t3 = to_timestamp(now, *leaps_);
    if (!t2 || !t3) {
      ++stats_->no_time;
      return 0;
    }
    packet r;
    r.version = rq->version;
    r.mode = static_cast<std::uint8_t>(mode::server);
    r.poll = rq->poll;
    r.origin = rq->transmit;
    r.receive = *t2;
    switch (admit(from.address(), now)) {
    case admission::reply:
      break;
    case admission::kiss: // RFC 5905 7.4: stratum 0, the code in the reference ID
      ++stats_->kisses;
      r.leap = 3;
      r.stratum = 0;
      r.reference_id = rate_code;
      r.receive = {};
      r.transmit = r.origin; // no time is given
      return encode(r, out);
    case admission::drop:
      return 0;
    }
    const server_status st = clock_->status();
    if (st.synchronized) {
      const int pending = leaps_->pending_at(now);
      r.leap = pending > 0 ? 1 : pending < 0 ? 2 : 0;
      r.stratum = st.stratum;
    } else {
      r.leap = 3;
      r.stratum = 16;
    }
    r.precision = st.precision;
    r.root_delay = to_short(st.root_delay);
    r.root_dispersion = to_short(st.root_dispersion);
    r.reference_id = st.reference_id;
    if (st.reference != instant{})
      r.reference = to_timestamp(st.reference, *leaps_).value_or(timestamp{});
    r.transmit = *t3;
    ++stats_->replies;
    return encode(r, out);
  }

  [[nodiscard]] Clock& clock() const noexcept { return *clock_; }

private:
  enum class admission : std::uint8_t { reply, kiss, drop };
  struct slot {
    typename endpoint::address_type address{};
    bool used = false;
    instant tat{};       // GCRA theoretical arrival time
    instant last_kiss{}; // valid when kissed
    bool kissed = false;
  };

  // A source no request can come from: a broadcast or multicast address (spoofed, to make
  // the reply reach many hosts). Address types without these predicates have neither.
  static bool group_source(const typename endpoint::address_type& a) noexcept {
    if constexpr (requires { a.is_multicast(); })
      if (a.is_multicast())
        return true;
    if constexpr (requires { a.is_broadcast(); })
      if (a.is_broadcast())
        return true;
    return false;
  }

  // GCRA: a request conforms when it comes no earlier than `burst - 1` intervals before
  // the theoretical arrival time; each conforming one moves that on by an interval.
  admission admit(const typename endpoint::address_type& a, instant now) noexcept {
    slot& s = slots_[index(a)];
    if (!s.used || !(s.address == a)) {
      if (s.used)
        ++stats_->evictions;
      s = slot{a, true, now, {}, false};
    }
    const duration interval = duration::nanoseconds(cfg_->min_interval.ns);
    const auto burst = static_cast<std::int64_t>(cfg_->burst > 0 ? cfg_->burst - 1 : 0);
    const duration tolerance = duration::nanoseconds(cfg_->min_interval.ns * burst);
    // The clock stepped backwards: the slot's times are in a future no request can reach
    // (a conforming request never leaves `tat` more than tolerance + interval ahead), and
    // would silence the client until the clock caught up. The slot starts afresh.
    if (s.tat - now > tolerance + interval || (s.kissed && s.last_kiss > now)) {
      s.tat = now;
      s.kissed = false;
    }
    if (s.tat < now)
      s.tat = now;
    if (s.tat - now <= tolerance) {
      s.tat = s.tat + interval;
      return admission::reply;
    }
    ++stats_->limited;
    if (!s.kissed || now - s.last_kiss >= duration::nanoseconds(cfg_->kiss_interval.ns)) {
      s.kissed = true;
      s.last_kiss = now;
      return admission::kiss;
    }
    ++stats_->dropped;
    return admission::drop;
  }
  std::size_t index(const typename endpoint::address_type& a) const noexcept {
    return static_cast<std::size_t>(
               random::siphash24(cfg_->seed, std::as_bytes(std::span(&a, 1)))) &
           (Clients - 1);
  }

  Clock* clock_;
  const leap_table* leaps_;
  const server_config* cfg_;
  server_stats* stats_;
  std::array<slot, Clients> slots_{};
};

// The server: a responder on a datagram socket.
template <io::datagram_socket Socket, io::timer_service Timers, server_clock Clock,
          std::size_t Clients = 64>
class server {
public:
  using endpoint = typename Socket::endpoint_type;

  server(Socket& s, Timers& t, Clock& c, const leap_table& leaps, buffer_pool& pool,
         const server_config& cfg, server_stats& stats) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), cfg_(&cfg), stats_(&stats),
        core_(c, leaps, cfg, stats) {}

  [[nodiscard]] vtr::frame_resource* coroutine_frame_resource() const noexcept {
    return cfg_->frames;
  }
  responder<endpoint, Clock, Clients>& core() noexcept { return core_; }

  // Answers requests until stopped. A failed receive or send waits (1 ms, doubling to 1 s)
  // instead of retrying at once.
  vtr::task<void> run(io::cancel_token stop) {
    time::duration backoff = time::milliseconds(1);
    while (!stop.requested()) {
      vtr::lease in = pool_->try_acquire();
      if (in.empty()) {
        ++stats_->no_buffer;
        co_await back_off(backoff, stop);
        continue;
      }
      auto c = co_await sock_->receive_from(std::move(in), stop);
      if (!c.status) {
        if (c.status.error() != io::error::canceled) {
          ++stats_->socket_errors;
          co_await back_off(backoff, stop);
        }
        continue;
      }
      const instant received = core_.clock().tai_now();
      // The request is copied out, then the reply is written in its buffer.
      std::array<std::byte, packet_size> rq{};
      const std::size_t n = c.buffer.size() < packet_size ? c.buffer.size() : packet_size;
      for (std::size_t i = 0; i < n; ++i)
        rq[i] = c.buffer.bytes()[i];
      vtr::lease out = std::move(c.buffer);
      out.clear(out.headroom());
      const std::size_t len = core_.respond(std::span(rq.data(), n), c.status->source, received,
                                            core_.clock().tai_now(), out.spare());
      if (len == 0)
        continue;
      out.commit(static_cast<std::uint32_t>(len));
      auto s = co_await sock_->send_to(std::move(out), c.status->source);
      if (!s.status) {
        ++stats_->socket_errors;
        co_await back_off(backoff, stop);
        continue;
      }
      backoff = time::milliseconds(1);
    }
  }

private:
  vtr::task<void> back_off(time::duration& d, io::cancel_token stop) {
    if (!co_await io::pause_until(*timers_, timers_->now() + d, stop) && !stop.requested())
      ++stats_->timer_failures;
    d = d * 2 > time::seconds(1) ? time::seconds(1) : d * 2;
  }

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  const server_config* cfg_;
  server_stats* stats_;
  responder<endpoint, Clock, Clients> core_;
};

} // namespace vtr::ntp
