// Connecting to a service by name: a resolver's A records for the name (over a dual-stack
// stream source, its AAAA records and then its A records, the families interleaved), then a
// connection from a stream source to each address in turn until one is made. What went wrong is a
// value the caller branches on (decision 0096 item 4.1): the name does not exist or has
// no address, the resolver timed out, it failed otherwise, every connection failed, or
// the caller canceled. Each attempt has its own deadline, so an address that drops SYNs
// does not hold the next for the source's own retransmission limit (RFC 8305 5 tries the
// next address sooner still; this tries them one at a time).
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
#include <utility>
#include <vtr/coro/task.hpp>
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
// A: the family is the stream source's, chosen at compile time). Each referenced object
// must outlive the connector; one connector serves any number of concurrent connects on
// its core.
template <class Resolver, stream_source Streams, io::timer_service Timers>
  requires std::same_as<typename Streams::endpoint_type, io::ipv4_endpoint> ||
           std::same_as<typename Streams::endpoint_type, io::ipv6_endpoint>
class connector {
public:
  using stream_type = typename Streams::stream_type;
  using endpoint_type = typename Streams::endpoint_type;
  // Whether the streams are dual-stack (the connect below that asks AAAA and A).
  static constexpr bool dual = std::same_as<endpoint_type, io::ipv6_endpoint>;

  connector(Resolver& resolver, Streams& streams, Timers& timers,
            const connect_config& cfg = {}) noexcept
      : resolver_(&resolver), streams_(&streams), timers_(&timers), cfg_(cfg) {}

  [[nodiscard]] const connector_stats& stats() const noexcept { return stats_; }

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

  // Over dual-stack streams: resolves `host`'s AAAA records, then its A records (not asked
  // after an AAAA answer of NXDOMAIN or a bad name: RFC 8020 2, the name has no records of
  // any type), and connects to the addresses' `port` in turn, the families interleaved
  // starting with IPv6 (RFC 8305 4, a First Address Family Count of one; RFC 6724 6's
  // default policy puts IPv6 first), the A records' addresses mapped. The lookups are asked
  // one after the other and the attempts made one at a time, each to its own bound (RFC
  // 8305 3 and 5 race them; this does not). With no address the status is name_not_found
  // when every lookup asked said the name has none, else the first other failure's.
  // `lookups` counts one per call. Throws: as the IPv4 connect.
  vtr::task<connection<stream_type, endpoint_type>> connect(const char* host, std::uint16_t port,
                                                            io::cancel_token stop)
    requires dual
  {
    connection<stream_type, endpoint_type> out;
    ++stats_.lookups;
    // The addresses, AAAA's at the even places and A's (mapped) at the odd ones, then
    // packed in that order: the families interleaved, IPv6 first.
    std::array<endpoint_type, 2 * max_addresses> order{};
    std::array<std::size_t, 2> counts{}; // [0] AAAA's, [1] A's
    std::array<status, 2> codes{};
    std::size_t asked = 0;
    while (asked < 2) {
      const bool v6 = asked == 0;
      const result answer = co_await resolver_->resolve(host, v6 ? type_aaaa : type_a, stop);
      codes[asked] = answer.code;
      for (std::size_t i = 0; answer.code == status::ok && i < answer.count; ++i)
        order[2 * i + asked] = {v6 ? answer.v6(i) : io::ipv6_address::mapped(answer.v4(i)), port};
      counts[asked] = answer.code == status::ok ? answer.count : 0;
      ++asked;
      if (answer.code == status::no_such_name || answer.code == status::bad_name ||
          stop.requested())
        break;
    }
    std::size_t count = 0; // packed in place: a place is never after the one it reads
    for (std::size_t i = 0; i < 2 * max_addresses; ++i)
      if (i / 2 < counts[i % 2])
        order[count++] = order[i];
    if (count == 0) {
      ++stats_.lookup_failures;
      out.status = lookups_status(std::span(codes.data(), asked), stop);
      co_return out;
    }
    out.status = connect_status::connect_failed;
    for (std::size_t i = 0; cfg_.valid() && i < count && !stop.requested(); ++i) {
      const endpoint_type to = order[i];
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

private:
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
};

} // namespace vtr::dns
