// Connecting to a service by name: a resolver's A records for the name, then a connection
// from a stream source to each address in turn until one is made. What went wrong is a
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

#include <cstdint>
#include <optional>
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

// A connection by name: the stream when `status` is connected, else empty.
template <class Stream>
struct connection {
  connect_status status = connect_status::canceled;
  std::optional<Stream> stream;
  io::ipv4_endpoint peer{}; // the address connected to (connected only)
  unsigned attempts = 0;    // connections tried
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

// Names to connections over `Resolver` (a dns::resolver over IPv4 sockets, or anything
// whose `resolve(host, type_a, token)` gives a dns::result) and `Streams` (a
// stream_source with IPv4 endpoints). Each referenced object must outlive the connector;
// one connector serves any number of concurrent connects on its core.
template <class Resolver, stream_source Streams, io::timer_service Timers>
  requires std::same_as<typename Streams::endpoint_type, io::ipv4_endpoint>
class connector {
public:
  using stream_type = typename Streams::stream_type;

  connector(Resolver& resolver, Streams& streams, Timers& timers,
            const connect_config& cfg = {}) noexcept
      : resolver_(&resolver), streams_(&streams), timers_(&timers), cfg_(cfg) {}

  [[nodiscard]] const connector_stats& stats() const noexcept { return stats_; }

  // Resolves `host` and connects to its addresses' `port`, in the order the answer gave
  // them. Every failure is in the status. Throws: what the resolver or the stream
  // source throws (`std::bad_alloc` for a frame, none from this tree's).
  vtr::task<connection<stream_type>> connect(const char* host, std::uint16_t port,
                                             io::cancel_token stop) {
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

private:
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
