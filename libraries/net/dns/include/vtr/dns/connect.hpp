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
  name_not_found,   // NXDOMAIN, a name with no A records, or not a valid host name
  resolver_timeout, // no server answered in time
  resolver_failure, // the servers failed (SERVFAIL, REFUSED, truncated), none is set, or no socket
  connect_failed,   // every address refused, was unreachable, or timed out
  canceled,         // the caller's token
};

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

// Names to connections over `Resolver` (a dns::resolver, or anything whose
// `resolve(host, type, token)` gives a dns::result) and `Streams` (a stream_source with
// IPv4 endpoints, which asks A records alone, or dual-stack IPv6 ones, which asks AAAA and
// A: the family is the stream source's, chosen at compile time). `Frames`: where a
// dual-stack connect's coroutine frames come from (decision 0040; the IPv4 connector takes
// none from it and holds nothing for it). Each referenced object must outlive the
// connector; one connector serves any number of concurrent connects on its core.
template <class Resolver, stream_source Streams, io::timer_service Timers,
          class Frames = vtr::alloc::default_pool>
  requires std::same_as<typename Streams::endpoint_type, io::ipv4_endpoint> ||
           std::same_as<typename Streams::endpoint_type, io::ipv6_endpoint>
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
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept
    requires dual
  {
    return frames_.get();
  }

  // Resolves `host` and connects to its addresses' `port`, in the order the answer gave
  // them. Every failure is in the status. Throws: what the resolver or the stream
  // source throws (`std::bad_alloc` for a frame, none from this tree's).
  vtr::task<connection<stream_type>> connect(const char* host, std::uint16_t port,
                                             io::cancel_token stop)
    requires(!dual)
  {
    connection<stream_type> out;
    ++stats_.lookups;
    const auto found = co_await resolver_->resolve(host, type_a, stop);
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
      auto made = co_await streams_->connect(to, src.token());
      if (made) {
        out.status = connect_status::connected;
        out.stream.emplace(std::move(*made));
        out.peer = to;
        co_return out;
      }
      ++stats_.attempt_failures;
      if (src.token().requested() && !stop.requested())
        ++stats_.attempt_timeouts;
    }
    if (stop.requested())
      out.status = connect_status::canceled;
    co_return out;
  }

  // Over dual-stack streams, Happy Eyeballs (RFC 8305; the order and timing are
  // happy_eyeballs.hpp's): asks `host`'s AAAA and then its A records at once, the A
  // records' addresses mapped, and races connections to the addresses' `port`, each
  // attempt to its own bound (`connect_config::attempt_timeout`), started a Connection
  // Attempt Delay apart (`happy_eyeballs_config`). The first connection wins; then every
  // other attempt and a lookup still asked are canceled, and the connect returns once each
  // has ended (cancellation is not reclamation), an attempt that connected too closed.
  // With no address the status is name_not_found when every lookup that answered said the
  // name has none, else the first other failure's (AAAA's before A's). `lookups` counts
  // one per call; `attempts` counts those started, `attempt_failures` those that failed
  // before a win. The connect must be awaited to its end: destroying it while its lookups
  // or attempts run is a contract violation (asserted). Throws: as the IPv4 connect, the
  // first exception a lookup or an attempt let escape, once every other has ended.
  vtr::task<connection<stream_type, endpoint_type>> connect(const char* host, std::uint16_t port,
                                                            io::cancel_token stop)
    requires dual;

private:
  // A bound on a dual-stack connect's wait for an event alone (each lookup's or attempt's
  // end wakes it sooner): a wait that ends with nothing done waits again.
  static constexpr time::duration idle_wait = time::seconds(1);

  // Wakes a race's connect when its end source is canceled: the win, the caller's stop.
  struct race_waker : io::cancel_registration {
    io::cancel_source* wake = nullptr;
    static void fire(io::cancel_registration* self) noexcept {
      static_cast<race_waker*>(self)->wake->request_cancel();
    }
  };
  // One dual-stack connect's state, in its frame: the decisions, the children's group, the
  // source that ends the race (the win, a name that does not exist, a child's exception or
  // the caller's stop) and what the connect returns. Members are destroyed waker first,
  // before the source it is registered with.
  struct race : detail::race_group {
    race(const happy_eyeballs_config& cfg, std::uint16_t port, bool enabled,
         io::cancel_token stop) noexcept
        : eyes(cfg, port, enabled), end(stop) {
      waker.wake = &wake;
      if (!end.token().register_callback(waker, &race_waker::fire))
        wake.request_cancel(); // already stopped
    }
    happy_eyeballs eyes;
    io::linked_cancel_source end;
    race_waker waker;
    connection<stream_type, endpoint_type> out;
  };
  // A race's lookup of `index` (happy_eyeballs::aaaa or a): its answer to the decisions.
  detail::race_child lookup(race& r, const char* host, std::size_t index);
  // A race's attempt to `to`: the first connection becomes the race's, a later one closed.
  detail::race_child attempt(race& r, endpoint_type to);
  // The race's status once every child ended; counts a lookup failure.
  void settle(race& r, io::cancel_token stop) noexcept;

  // The status of lookups that gave no address, with their codes in the order asked.
  static connect_status lookups_status(std::span<const status> codes,
                                       io::cancel_token stop) noexcept {
    for (const status code : codes)
      if (lookup_status(code, stop) != connect_status::name_not_found)
        return lookup_status(code, stop);
    return connect_status::name_not_found;
  }

  static connect_status lookup_status(status code, io::cancel_token stop) noexcept {
    switch (code) {
    case status::ok: // an answer with no address
    case status::no_such_name:
    case status::no_data:
    case status::bad_name:
      return connect_status::name_not_found;
    case status::timed_out:
      return stop.requested() ? connect_status::canceled : connect_status::resolver_timeout;
    case status::canceled:
      return connect_status::canceled;
    case status::server_failure:
    case status::no_servers:
    case status::no_resources:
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
