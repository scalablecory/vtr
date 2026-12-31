// Compiled only in the freestanding profiles, beside probe.cpp: network, tls-connect,
// web-client and ntp-keeper are templates over a network, and no library source builds them. So
// they are compiled here for every freestanding target, the 32-bit ones included, on a network of
// a board's kind that is broken. Built, never run.
#include "broken_board.hpp"

#include <cstddef>
#include <span>
#include <string_view>

#include <vtr/dns/over_tls.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/receive_spread.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/told_time.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/client.hpp>
#include <vtr/x509/certificate.hpp>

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

// The same on names that are looked up in private.
using roots_type = std::span<const x509::certificate>;
task<std::size_t> visit_in_private(board& plain, roots_type roots) {
  const ntp::answer told = co_await ntp::ask(plain, "192.0.2.123");
  net::told_time clock(told, plain.loop());
  dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}},
                    {.authorities = roots, .clock = clock});
  auto line =
      co_await tls::connect(net, "lab.example", 443, {.authorities = roots, .clock = clock});
  co_return net.why().size() + (line.alpn().empty() ? 0 : 1);
}

} // namespace network_freestanding

// The core of a frame by a card's rule.
std::size_t spread_probe(const vtr::net::receive_spread& rule, std::span<const std::byte> frame);
std::size_t spread_probe(const vtr::net::receive_spread& rule, std::span<const std::byte> frame) {
  return vtr::net::steer(rule, frame).core;
}

std::size_t private_probe(network_freestanding::board& net, network_freestanding::roots_type roots);
std::size_t private_probe(network_freestanding::board& net,
                          network_freestanding::roots_type roots) {
  return vtr::net::run(net, [&](network_freestanding::board& on) {
    return network_freestanding::visit_in_private(on, roots);
  });
}

std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure);
std::size_t network_probe(network_freestanding::board& net, vtr::tls::connect_options secure) {
  return vtr::net::run(net, [&](network_freestanding::board& on) {
    return network_freestanding::visit(on, secure, {});
  });
}
