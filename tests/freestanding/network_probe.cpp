// Compiled only in the freestanding profiles, beside probe.cpp: network, tls-connect,
// web-client and ntp-keeper are templates over a network, and no library source builds them. So
// they are compiled here for every freestanding target, the 32-bit ones included, on a network of
// a board's kind that is broken. Built, never run.
#include "broken_board.hpp"

#include <cstddef>
#include <string_view>

#include <utility>

#include <vtr/dns/kept_connections.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/client.hpp>

namespace network_freestanding {

task<std::size_t> visit(board& net, tls::connect_options secure, io::cancel_token stop) {
  no_names names;
  auto line = co_await net::connect(net, names, "lab.example", 80, stop);
  auto sealed = co_await tls::connect(net, "lab.example", 443, secure, stop);
  web::client plain(net); // without https, as this network has no authorities
  auto page = co_await plain.get("http://lab.example/");
  const std::string_view text = co_await page.text();
  web::client web(net, {.authorities = secure.authorities, .clock = secure.clock});
  auto other = co_await web.post("https://lab.example/", "21.5", {}, stop);
  const ntp::answer told = co_await ntp::ask(net, "time.example");
  const auto later = co_await ntp::ask(net, names, "time.example", {.exchanges = 2}, stop);
  const auto known = static_cast<std::size_t>(told.at(net.loop().now()).utc().posix);
  co_return text.size() + (line ? 1 : 0) + (sealed ? 1 : 0) + (other ? 1 : 0) + known +
      (later ? 1 : 0);
}

// Name servers over connections that are kept, each secured with TLS.
struct secure_opener {
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = tls::secure_stream<board::stream_type>;
  task<stream_type> operator()(const io::ipv6_endpoint& to) {
    auto below = co_await net->connect(to, {});
    co_return co_await tls::over(*net, std::move(*below), "dns.example", secure);
  }
  random::generator& random() noexcept { return *numbers; }
  board* net;
  random::generator* numbers;
  tls::connect_options secure;
};
using secure_lines = dns::kept_connections<secure_opener>;

task<dns::status> look_up(secure_lines& lines, exec::executor& loop, paged_buffer_pool<>& buffers) {
  dns::resolver<secure_lines, exec::executor> names(lines, loop, buffers, {.seed = {1, 2}});
  const auto found = co_await names.resolve("lab.example", dns::family::ipv4);
  co_return found.code;
}

} // namespace network_freestanding

vtr::task<vtr::dns::status> kept_probe(network_freestanding::secure_lines& lines,
                                       vtr::exec::executor& loop,
                                       vtr::paged_buffer_pool<>& buffers);
vtr::task<vtr::dns::status> kept_probe(network_freestanding::secure_lines& lines,
                                       vtr::exec::executor& loop,
                                       vtr::paged_buffer_pool<>& buffers) {
  return network_freestanding::look_up(lines, loop, buffers);
}

std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure);
std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure) {
  return vtr::net::run(net, [&](network_freestanding::board& on) {
    return network_freestanding::visit(on, secure, {});
  });
}
