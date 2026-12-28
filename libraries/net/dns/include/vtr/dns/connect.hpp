// Connecting to a service by name. Over an IPv4 stream source: a resolver's A records for
// the name, then a connection to each address in turn until one is made, each attempt to
// its own deadline, so an address that drops SYNs does not hold the next for the source's
// own retransmission limit. Over a dual-stack stream source: Happy Eyeballs (RFC 8305,
// happy_eyeballs.hpp), the AAAA and A lookups in flight together and the attempts started
// a Connection Attempt Delay apart and raced, the first connection winning. What went
// wrong is a value the caller branches on (decision 0096 item 4.1): the name does not
// exist or has no address, the resolver timed out, it failed otherwise, every connection
// failed, or the caller canceled.
//
//   dns::connector c(resolver, streams, timers);
//   auto conn = co_await c.connect("time.example", 80, stop);
//   if (conn.status == dns::connect_status::connected) use(*conn.stream);
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/detail/race.hpp>
#include <vtr/dns/happy_eyeballs.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>

namespace vtr::dns {

// How a connect by name ended.
enum class connect_status : std::uint8_t {
  connected,
  name_not_found,   // NXDOMAIN, no address of the family, or not a host name
  resolver_timeout, // no server answered in time
  resolver_failure, // the servers failed (SERVFAIL, REFUSED, truncated), or none is set
  connect_failed,   // every address refused, was unreachable, or timed out
  canceled,         // the caller's token
  no_resources,     // the lookup found no socket or buffer free here: other servers do not help
  local_name,       // a name under .local that no server is told: status::local_name
};

// Words for it, for a display or a log.
[[nodiscard]] constexpr const char* describe(connect_status code) noexcept {
  switch (code) {
  case connect_status::connected:
    return "connected";
  case connect_status::name_not_found:
    return "no address was found for the name";
  case connect_status::resolver_timeout:
    return "no name server gave a usable answer in time";
  case connect_status::resolver_failure:
    return "the name servers could not say, or none is known";
  case connect_status::connect_failed:
    return "nothing at the name's addresses took the connection";
  case connect_status::canceled:
    return "the connect was given up";
  case connect_status::local_name:
    return "names under .local are found on the local network (mdns), not by a server";
  case connect_status::no_resources:
    break;
  }
  return "this machine has no socket or buffer free";
}

// A connection by name: the stream when `status` is connected, else empty. `Endpoint` is
// the stream source's (io::ipv6_endpoint for a dual-stack one, an IPv4 peer mapped).
template <class Stream, class Endpoint = io::ipv4_endpoint>
struct connection {
  connect_status status = connect_status::canceled;
  std::optional<Stream> stream;
  Endpoint peer{};       // the address connected to (connected only)
  unsigned attempts = 0; // connections tried
};

// A connector's settings.
struct connect_config {
  // Each connection attempt's bound, from its SYN to its establishment.
  time::duration attempt_timeout = time::seconds(5);
  // A connector with a bound that is not positive tries no address (connect_failed).
  [[nodiscard]] constexpr bool valid() const noexcept { return attempt_timeout > time::duration{}; }
};

// What a connector counted: lookups and their failures, attempts and theirs.
struct connector_stats {
  std::uint64_t lookups = 0, lookup_failures = 0, attempts = 0, attempt_failures = 0,
                attempt_timeouts = 0;
};

// A stream source a connector takes: IPv4 endpoints, or dual-stack IPv6 ones.
template <class S>
concept connect_streams =
    stream_source<S> && (std::same_as<typename S::endpoint_type, io::ipv4_endpoint> ||
                         std::same_as<typename S::endpoint_type, io::ipv6_endpoint>);

// Names to connections over `Resolver` (a dns::resolver, or anything whose
// `resolve(host, type, token)` gives a dns::result) and `Streams` (a stream_source with
// IPv4 endpoints, which asks A records alone, or dual-stack IPv6 ones, which asks AAAA and
// A: the family is the stream source's, chosen at compile time). `Frames`: where a
// dual-stack connect's coroutine frames come from (decision 0040; the IPv4 connector takes
// none from it and holds nothing for it). Each referenced object must outlive the
// connector; one connector serves any number of concurrent connects on its core.
template <class Resolver, connect_streams Streams, io::timer_service Timers,
          class Frames = vtr::alloc::default_pool>
class connector {
public:
  using stream_type = typename Streams::stream_type;
  using endpoint_type = typename Streams::endpoint_type;
  // Whether the streams are dual-stack (the connect below that asks AAAA and A).
  static constexpr bool dual = std::same_as<endpoint_type, io::ipv6_endpoint>;
  static_assert(vtr::frame_allocator_source<Frames>);

  connector(Resolver& resolver, Streams& streams, Timers& timers,
            const connect_config& cfg = {}) noexcept
    requires(!dual)
      : resolver_(&resolver), streams_(&streams), timers_(&timers), cfg_(cfg) {}
  // Over dual-stack streams: `eyeballs` times the racing (RFC 8305), and the frames come
  // from `frames` (a stateful allocator must outlive the connector).
  connector(Resolver& resolver, Streams& streams, Timers& timers, const connect_config& cfg = {},
            const happy_eyeballs_config& eyeballs = {},
            Frames& frames = vtr::default_frames) noexcept
    requires dual
      : resolver_(&resolver), streams_(&streams), timers_(&timers), cfg_(cfg), race_cfg_(eyeballs),
        frames_(frames) {}

  [[nodiscard]] const connector_stats& stats() const noexcept { return stats_; }
  // The dual-stack connect's frames, and its children's: `Frames` (frame.hpp's
  // frame_allocator_owner). The IPv4 connect's frame comes from the default pool.
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept {
    if constexpr (dual)
      return frames_.get();
    else
      return vtr::alloc::default_pool{};
  }

  // Resolves `host` and connects to its addresses' `port`, in the order the answer gave
  // them. Every failure is in the status. `context`, when given (one value: a caller's
  // web::cause, the operation the connect is made for), goes to each of its lookups as
  // `resolve`'s fourth argument, when the resolver takes one; without it the connect is
  // what it is without (no field, no argument). Throws: what the resolver or the stream
  // source throws, and `out_of_space` (`no_space`) when a frame is refused.
  template <class... Context>
  vtr::task<connection<stream_type>> connect(const char* host, std::uint16_t port,
                                             io::cancel_token stop, Context... context)
    requires(!dual && sizeof...(Context) <= 1)
  {
    return connect_v4(host, port, stop, no_watch{}, context...);
  }
  // connect, with `watch` given to each attempt's connect, where the stream source takes one
  // (`streams.connect(to, token, watch)`: netstack's tcp_stream_source and net::tcp_watch,
  // told what the attempt waits on, decision 0244 amendment A4). `watch` outlives the connect.
  template <class Watch, class... Context>
  vtr::task<connection<stream_type>> connect_watched(const char* host, std::uint16_t port,
                                                     io::cancel_token stop, Watch& watch,
                                                     Context... context)
    requires(!dual && sizeof...(Context) <= 1 &&
             requires(Streams& streams, endpoint_type to, io::cancel_token token) {
               streams.connect(to, token, watch);
             })
  {
    return connect_v4(host, port, stop, &watch, context...);
  }

private:
  // The IPv4 connect's watch when it has none.
  struct no_watch {};
  // The IPv4 connect, `watch` a Watch* or no_watch (connect, connect_watched).
  template <class Watch, class... Context>
  vtr::task<connection<stream_type>> connect_v4(const char* host, std::uint16_t port,
                                                io::cancel_token stop, Watch watch,
                                                Context... context) {
    connection<stream_type> out;
    ++stats_.lookups;
    const auto found = co_await resolve_in(host, type_a, stop, context...);
    if (found.code != status::ok || found.count == 0) {
      ++stats_.lookup_failures;
      out.status = lookup_status(found.code, stop);
      co_return out;
    }
    out.status = connect_status::connect_failed;
    for (std::size_t i = 0; cfg_.valid() && i < found.count && !stop.requested(); ++i) {
      const io::ipv4_endpoint to{found.v4(i), port};
      ++out.attempts;
      ++stats_.attempts;
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), timers_->now() + cfg_.attempt_timeout);
      if constexpr (std::is_same_v<Watch, no_watch>) {
        auto made = co_await streams_->connect(to, src.token());
        if (made) {
          take(out, std::move(*made), to);
          co_return out;
        }
      } else {
        auto made = co_await streams_->connect(to, src.token(), *watch);
        if (made) {
          take(out, std::move(*made), to);
          co_return out;
        }
      }
      ++stats_.attempt_failures;
      if (src.token().requested() && !stop.requested())
        ++stats_.attempt_timeouts;
    }
    if (stop.requested())
      out.status = connect_status::canceled;
    co_return out;
  }
  // The IPv4 connect's connection to `to`, made.
  static void take(connection<stream_type>& out, stream_type&& made,
                   io::ipv4_endpoint to) noexcept {
    out.status = connect_status::connected;
    out.stream.emplace(std::move(made));
    out.peer = to;
  }

public:

  // Over dual-stack streams, Happy Eyeballs (RFC 8305; the order and timing are
  // happy_eyeballs.hpp's): asks `host`'s AAAA and then its A records at once, the A
  // records' addresses mapped, and races connections to the addresses' `port`, each
  // attempt to its own bound (`connect_config::attempt_timeout`), started a Connection
  // Attempt Delay apart (`happy_eyeballs_config`). The first connection wins; then every
  // other attempt and a lookup still asked are canceled, and the connect returns once each
  // has ended (cancellation is not reclamation), an attempt that connected too closed.
  // With no address the status is name_not_found when every lookup that answered said the
  // name has none (local_name when it is one under .local), else the first other failure's
  // (AAAA's before A's). `lookups` counts
  // one per call; `attempts` counts those started, `attempt_failures` those that failed
  // before a win. The connect must be awaited to its end: destroying it while its lookups
  // or attempts run is a contract violation (asserted). Throws: as the IPv4 connect, the
  // first exception a lookup or an attempt let escape, or the refusal of one's frame,
  // once every other has ended. `context`: as the IPv4 connect's, to both lookups.
  template <class... Context>
  vtr::task<connection<stream_type, endpoint_type>>
  connect(const char* host, std::uint16_t port, io::cancel_token stop, Context... context)
    requires(dual && sizeof...(Context) <= 1);

private:
  // The resolver's lookup of `host`'s `type`, with `context` when given and the resolver
  // takes it (the connect's comment): the resolver's own task, so no frame of this one.
  template <class... Context>
  auto resolve_in(const char* host, std::uint16_t type, io::cancel_token stop,
                  const Context&... context) {
    if constexpr (requires { resolver_->resolve(host, type, stop, context...); })
      return resolver_->resolve(host, type, stop, context...);
    else
      return resolver_->resolve(host, type, stop);
  }
  // A bound on a dual-stack connect's wait for an event alone (each lookup's or attempt's
  // end wakes it sooner): a wait that ends with nothing done waits again.
  static constexpr time::duration idle_wait = time::seconds(1);

  // One dual-stack connect's state, in its frame: the decisions, the children's group, the
  // source that ends the race (linked to the caller's stop; canceled once the race is
  // over) and what the connect returns. The caller's stop wakes the connect through its
  // children: every wait longer than the 10 ms floor has a lookup or an attempt in flight,
  // which the stop ends.
  struct race : detail::race_group {
    race(const happy_eyeballs_config& cfg, std::uint16_t port, bool enabled,
         io::cancel_token stop) noexcept
        : eyes(cfg, port, enabled), end(stop) {}
    happy_eyeballs eyes;
    io::linked_cancel_source end;
    connection<stream_type, endpoint_type> out;
  };
  // A race's lookup of `index` (happy_eyeballs::aaaa or a): its answer to the decisions.
  // `context`: the connect's, copied into the lookup's frame (none: nothing).
  template <class... Context>
  detail::race_child lookup(race& r, const char* host, std::size_t index, Context... context);
  // A race's attempt to `to`: the first connection becomes the race's, a later one closed.
  detail::race_child attempt(race& r, endpoint_type to);
  // The race's status once every child ended; counts a lookup failure.
  void settle(race& r, io::cancel_token stop) noexcept;

  // The status of lookups that gave no address, with their codes in the order asked.
  static connect_status lookups_status(std::span<const status> codes,
                                       io::cancel_token stop) noexcept {
    connect_status none = connect_status::name_not_found;
    for (const status code : codes) {
      const connect_status one = lookup_status(code, stop);
      if (one == connect_status::local_name)
        none = one;
      else if (one != connect_status::name_not_found)
        return one;
    }
    return none;
  }

  static connect_status lookup_status(status code, io::cancel_token stop) noexcept {
    switch (code) {
    case status::ok: // an answer with no address
    case status::no_such_name:
    case status::no_data:
    case status::bad_name:
      return connect_status::name_not_found;
    case status::local_name:
      return connect_status::local_name;
    case status::timed_out:
      return stop.requested() ? connect_status::canceled : connect_status::resolver_timeout;
    case status::canceled:
      return connect_status::canceled;
    case status::no_resources:
      return connect_status::no_resources;
    case status::server_failure:
    case status::no_servers:
      break;
    }
    return connect_status::resolver_failure;
  }

  Resolver* resolver_;
  Streams* streams_;
  Timers* timers_;
  connect_config cfg_;
  connector_stats stats_{};
  // The dual-stack connector's racing settings and frames; nothing in the IPv4 one.
  struct no_race {};
  struct no_frames {};
  [[no_unique_address]] std::conditional_t<dual, happy_eyeballs_config, no_race> race_cfg_{};
  [[no_unique_address]] std::conditional_t<dual, vtr::alloc::held_allocator<Frames>, no_frames>
      frames_;
};

} // namespace vtr::dns

#include <vtr/dns/detail/connect_impl.hpp> // IWYU pragma: export
