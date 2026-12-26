// A TCP connection to a name (decision 0261):
//
//   auto names = net.resolver();
//   auto lab = co_await net::connect(net, names, "lab.example", 7000);
//
// It looks the name up, for IPv6 and IPv4, and tries the addresses side by side (dns's
// connector, RFC 8305), so a dead address costs a quarter of a second and not a minute. An
// address as text ("192.0.2.7", "2001:db8::7") is a name too, and nobody is asked for it.
//
// What fails is thrown, with the step that failed: `connect_error`.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/network.hpp>

namespace vtr::net {

// Why there is no connection. All but `no_memory` are a connection_failure.
enum class connect_error : std::uint8_t {
  no_such_name,   // the name servers know no address for it, or it is no name
  names_silent,   // no name server answered
  names_failed,   // the name servers could not say, or none is set
  nobody_answers, // every address refused, or took too long
  no_memory,      // this machine has no socket or buffer left: out_of_space
  local_name,     // a name under .local, which nobody here answers and no name server is asked for
};

constexpr error_list<connect_error, 6> errors_of(connect_error) noexcept {
  using enum connect_error;
  return {"connect",
          {{no_such_name, "there is no such name"},
           {names_silent, "no name server answered"},
           {names_failed, "the name servers could not say, or none is set"},
           {nobody_answers, "nobody answers there"},
           {no_memory, "this machine has no socket or memory left for a connection"},
           {local_name, "names under .local are found on the local network, by mDNS, which was "
                        "not asked"}}};
}
constexpr errc to_errc(connect_error code) noexcept {
  switch (code) {
  case connect_error::no_such_name:
  case connect_error::local_name:
    return errc::not_found;
  case connect_error::names_silent:
    return errc::timed_out;
  case connect_error::names_failed:
    return errc::io_failure;
  case connect_error::nobody_answers:
    return errc::host_unreachable;
  case connect_error::no_memory:
    break;
  }
  return errc::no_space;
}

namespace detail {

// A network's connections as dns::connector takes them.
template <class Network>
struct connections_of {
  using stream_type = typename Network::stream_type;
  using endpoint_type = io::ipv6_endpoint;
  Network* net;
  auto connect(io::ipv6_endpoint to, io::cancel_token stop) { return net->connect(to, stop); }
};

// The error for how the connector ended, which is neither `connected` nor `canceled`.
constexpr connect_error why(dns::connect_status ended) noexcept {
  switch (ended) {
  case dns::connect_status::name_not_found:
    return connect_error::no_such_name;
  case dns::connect_status::local_name:
    return connect_error::local_name;
  case dns::connect_status::resolver_timeout:
    return connect_error::names_silent;
  case dns::connect_status::resolver_failure:
    return connect_error::names_failed;
  case dns::connect_status::no_resources:
    return connect_error::no_memory;
  default:
    return connect_error::nobody_answers;
  }
}

// The stream, or null when `stop` came first. Throws as connect does.
template <network Network, class Names>
task<std::optional<typename Network::stream_type>>
connect_or_stop(Network& net, Names& names, std::string_view host, std::uint16_t port,
                io::cancel_token stop) {
  io::legacy_stream_source<connections_of<Network>> streams({&net});
  dns::connector connector(names, streams, net.loop());
  const dns::host_text name(host); // it ends in a zero, which the connector wants
  auto made = co_await connector.connect(name.c_str() ? name.c_str() : "", port, stop);
  if (made.stream)
    co_return std::move(made.stream->converted());
  if (made.status == dns::connect_status::canceled)
    co_return std::nullopt;
  if (made.status == dns::connect_status::no_resources)
    raise<out_of_space>(connect_error::no_memory);
  raise<connection_failure>(why(made.status));
}

template <class T>
task<T> never_stopped(task<std::optional<T>> work) {
  auto made = co_await std::move(work);
  co_return std::move(*made); // there was no token
}

} // namespace detail

// A connection to `host`, looked up by `names`, at `port`. `host` is read until the task has
// ended. Without a time limit of its own: io::within gives one. With a token the task gives a
// std::optional, empty when it was stopped.
// Throws: connection_failure (no_such_name, local_name, names_silent, names_failed,
// nobody_answers) and
// out_of_space (no_memory), all connect_error; what `names` throws.
template <network Network, class Names>
task<std::optional<typename Network::stream_type>>
connect(Network& net, Names& names, std::string_view host, std::uint16_t port,
        io::cancel_token stop) {
  return detail::connect_or_stop(net, names, host, port, stop);
}
template <network Network, class Names>
task<typename Network::stream_type> connect(Network& net, Names& names, std::string_view host,
                                            std::uint16_t port) {
  return detail::never_stopped(detail::connect_or_stop(net, names, host, port, {}));
}

} // namespace vtr::net
