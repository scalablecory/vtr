// Compiled only in the freestanding profiles, beside probe.cpp: network, tls-connect and
// web-client are templates over a network, and no library source builds them. So they are
// compiled here for every freestanding target, the 32-bit ones included, on a network of a
// board's kind that is broken. Built, never run.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/client.hpp>

#if __STDC_HOSTED__
#error "network_probe must be compiled freestanding"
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

task<std::size_t> visit(board& net, tls::connect_options secure, io::cancel_token stop) {
  no_names names;
  auto line = co_await net::connect(net, names, "lab.example", 80, stop);
  auto sealed = co_await tls::connect(net, "lab.example", 443, secure, stop);
  web::client plain(net); // without https, as this network has no authorities
  auto page = co_await plain.get("http://lab.example/");
  const std::string_view text = co_await page.text();
  web::client web(net, {.authorities = secure.authorities, .clock = secure.clock});
  auto other = co_await web.post("https://lab.example/", "21.5", {}, stop);
  co_return text.size() + (line ? 1 : 0) + (sealed ? 1 : 0) + (other ? 1 : 0);
}

} // namespace network_freestanding

std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure);
std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure) {
  return vtr::net::run(net, [&](network_freestanding::board& on) {
    return network_freestanding::visit(on, secure, {});
  });
}
