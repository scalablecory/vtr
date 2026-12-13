// The SNTP client (RFC 4330): measures a server's offset and delay. Generic over any
// io::datagram_socket, any io::timer_service and a TAI clock the composition provides;
// judge_reply is the sans-I/O core, the coroutines only move datagrams. It sets no clock:
// it reports samples for the composition to apply.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ntp {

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

  // Refuses a timeout that is not positive, no attempts, a poll interval that is not
  // positive, and a longest interval under the poll interval as run() raises it. query()
  // and run() return query_error::invalid_config for a config that is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept;
};
inline constexpr time::duration min_poll_interval = time::seconds(15);

constexpr bool client_config::valid() const noexcept {
  const time::duration floor =
      poll_interval < min_poll_interval ? min_poll_interval : poll_interval;
  return timeout > time::duration{} && attempts > 0 && poll_interval > time::duration{} &&
         max_poll_interval >= floor;
}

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
  invalid_config, // client_config::valid() is false: nothing was sent
};

struct client_stats {
  std::uint64_t queries = 0, sent = 0, accepted = 0, kisses = 0, timeouts = 0;
  std::uint64_t ignored = 0;        // replies that did not match (source, nonce) or made no sense
  std::uint64_t unsynchronized = 0; // replies from an unsynchronized server
  std::uint64_t no_buffer = 0, socket_errors = 0;
  std::uint64_t lookups = 0, lookup_failures = 0; // run_named: the server's name resolved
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

// `Frames`: where the client's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the client.
template <io::datagram_socket Socket, io::timer_service Timers, tai_clock Clock,
          class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using endpoint = typename Socket::endpoint_type;

  client(Socket& s, Timers& t, Clock& c, const leap_table& leaps, buffer_pool& pool,
         const client_config& cfg, client_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), clock_(&c), leaps_(&leaps), pool_(&pool), cfg_(&cfg),
        stats_(&stats), rng_(cfg.seed), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // One exchange with `server`, up to `attempts` tries of `timeout` each: the sample, or
  // why there is none. Replies that do not match the request in flight are ignored. The
  // frame comes from `Frames`.
  vtr::task<std::expected<sample, query_error>> query(endpoint server, io::cancel_token stop = {}) {
    auto&& f = frames_.get(); // a stateless allocator's address is not kept
    return query(std::allocator_arg, f, server, stop);
  }
  // The same with the frame from `a` (run() reuses one block for every poll).
  template <vtr::frame_allocator_source A>
  vtr::task<std::expected<sample, query_error>> query(std::allocator_arg_t, A&, endpoint server,
                                                      io::cancel_token stop = {}) {
    ++stats_->queries;
    if (!cfg_->valid())
      co_return std::unexpected(query_error::invalid_config);
    query_error last = query_error::timeout;
    for (unsigned attempt = 0; attempt < cfg_->attempts; ++attempt) {
      if (stop.requested())
        co_return std::unexpected(query_error::canceled);
      const time::instant until = timers_->now() + cfg_->timeout;
      if (!leaps_->to_utc(clock_->tai_now()))
        co_return std::unexpected(query_error::no_time);
      // The attempt's deadline bounds the receive (attempts x timeout bounds a query).
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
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
  // Local failures (no buffer, a socket error) retry at the current interval. Returns why
  // it ended; invalid_config at once, without a query, for a config that is not valid.
  vtr::task<query_error> run(endpoint server, void (*on_sample)(void* ctx, const sample&) noexcept,
                             void* ctx, io::cancel_token stop) {
    if (!cfg_->valid())
      co_return query_error::invalid_config;
    time::duration floor =
        cfg_->poll_interval < min_poll_interval ? min_poll_interval : cfg_->poll_interval;
    time::duration interval = floor;
    const auto doubled = [&](time::duration d) {
      return d * 2 > cfg_->max_poll_interval ? cfg_->max_poll_interval : d * 2;
    };
    // One block for every poll's query frame (decision 0040).
    vtr::alloc::single_instance_over<Frames> frames(frames_.get());
    for (;;) {
      const time::instant started = timers_->now();
      auto r = co_await query(std::allocator_arg, frames, server, stop);
      if (r) {
        on_sample(ctx, *r);
        interval = floor;
      } else if (r.error() == query_error::kiss_deny || r.error() == query_error::kiss_restrict ||
                 r.error() == query_error::canceled) {
        co_return r.error();
      } else if (r.error() == query_error::kiss_rate) {
        floor = doubled(interval > floor ? interval : floor);
        interval = floor;
      } else if (r.error() == query_error::timeout || r.error() == query_error::kiss_other) {
        interval = doubled(interval);
      }
      // From this query's start, with the interval as the reply left it: a RATE kiss
      // lengthens the pause that follows it, not the one after.
      co_await io::pause_until(*timers_, started + interval, stop);
      if (stop.requested())
        co_return query_error::canceled;
    }
  }

  // run() for a server given by name (RFC 4330 10.6): `name.resolve(stop)` gives the address
  // and when the answer ends (its TTL); it is asked again only then (10.7: no more often
  // than the TTL), between polls, so a server whose address changes is followed. A failed
  // lookup is retried after the current poll interval, which backs off as a silent
  // server's does. Ends as run() does. `Name`: `resolve(token)` awaits to an optional of
  // something with `server` (an endpoint) and `expires` (an instant); `dns::named_endpoint`
  // is one.
  template <class Name>
  vtr::task<query_error> run_named(Name& name, void (*on_sample)(void* ctx, const sample&) noexcept,
                                   void* ctx, io::cancel_token stop) {
    if (!cfg_->valid())
      co_return query_error::invalid_config;
    time::duration floor =
        cfg_->poll_interval < min_poll_interval ? min_poll_interval : cfg_->poll_interval;
    time::duration interval = floor;
    const auto doubled = [&](time::duration d) {
      return d * 2 > cfg_->max_poll_interval ? cfg_->max_poll_interval : d * 2;
    };
    vtr::alloc::single_instance_over<Frames> frames(frames_.get());
    endpoint server{};
    bool known = false;
    time::instant expires{};
    for (;;) {
      const time::instant started = timers_->now();
      if (!known || !(started < expires)) {
        ++stats_->lookups;
        auto found = co_await name.resolve(stop);
        if (stop.requested())
          co_return query_error::canceled;
        if (found) {
          server = found->server;
          expires = found->expires;
          known = true;
        } else if (!known) {
          ++stats_->lookup_failures;
          interval = doubled(interval);
        } else {
          ++stats_->lookup_failures; // keep the last address until a lookup succeeds
        }
      }
      if (known) {
        auto r = co_await query(std::allocator_arg, frames, server, stop);
        if (r) {
          on_sample(ctx, *r);
          interval = floor;
        } else if (r.error() == query_error::kiss_deny || r.error() == query_error::kiss_restrict ||
                   r.error() == query_error::canceled) {
          co_return r.error();
        } else if (r.error() == query_error::kiss_rate) {
          floor = doubled(interval > floor ? interval : floor);
          interval = floor;
        } else if (r.error() == query_error::timeout || r.error() == query_error::kiss_other) {
          interval = doubled(interval);
        }
      }
      co_await io::pause_until(*timers_, started + interval, stop);
      if (stop.requested())
        co_return query_error::canceled;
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
  auto wait_out(time::instant until, io::cancel_token stop) noexcept {
    return io::pause_until(*timers_, until, stop);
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
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
};

} // namespace vtr::ntp
