// A network of a board's kind on which everything fails, for the probes that compile templates
// over a network (network_probe.cpp, serve_probe.cpp). Built, never run.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

#if __STDC_HOSTED__
#error "a probe must be compiled freestanding"
#endif

namespace network_freestanding {

using namespace vtr;

// The failing listener and socket of async-io, for IPv6 endpoints.
struct listener {
  using stream_type = io::testing::failing_stream;
  using endpoint_type = io::ipv6_endpoint;
  io::testing::ready_raising<io::outcome<stream_type>, io::is_accept_outcome>
  accept(io::cancel_token = {}) {
    return {std::unexpected(io::error::no_buffer_space)};
  }
  endpoint_type local_endpoint() const noexcept { return {}; }
};
struct socket {
  using endpoint_type = io::ipv6_endpoint;
  io::testing::ready_raising<io::completion<io::datagram_info<endpoint_type>>,
                             io::is_datagram_outcome>
  receive_from(vtr::lease buffer, io::cancel_token = {}) {
    return {{std::unexpected(io::error::io_failure), std::move(buffer)}};
  }
  io::testing::ready_raising<io::completion<std::size_t>, io::is_datagram_outcome>
  send_to(vtr::lease buffer, endpoint_type, io::cancel_token = {}) {
    return {{std::unexpected(io::error::io_failure), std::move(buffer)}};
  }
  void set_ttl(std::uint8_t) {}
  endpoint_type local_endpoint() const noexcept { return {}; }
};
// Knows no name.
struct no_names {
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token) {
    dns::result none;
    none.type = type;
    none.code = dns::status::no_such_name;
    co_return none;
  }
};
struct no_chance {
  static bool fill(std::span<std::byte>) noexcept { return false; }
};

// What a board has: no list of authorities, and no time of day.
struct board {
  using stream_type = io::testing::failing_stream;
  using listener_type = listener;
  using socket_type = socket;
  using endpoint_type = io::ipv6_endpoint;
  using resolver_type = no_names;

  exec::executor* on;
  exec::executor& loop() noexcept { return *on; }
  bool poll() noexcept { return false; }
  void wait(time::instant) noexcept {}
  task<io::outcome<stream_type>> connect(endpoint_type, io::cancel_token) {
    co_return stream_type{};
  }
  listener listen(endpoint_type) { return {}; }
  socket bind(endpoint_type) { return {}; }
  resolver_type resolver() { return {}; }
  no_chance chance;
  no_chance& entropy() noexcept { return chance; }
};
static_assert(net::network<board>);

} // namespace network_freestanding
