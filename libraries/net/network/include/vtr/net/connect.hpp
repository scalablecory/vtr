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

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/resolver.hpp>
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
  // The machine's own trouble, from a network that knows it (trouble_of).
  no_cable,       // nothing is plugged in, or what is at the other end is off
  no_address,     // nobody gave this machine an address
  no_name_server, // this machine was told of none
  not_running,    // its net::run is over: who still works does so too late
};

constexpr error_list<connect_error, 10> errors_of(connect_error) noexcept {
  using enum connect_error;
  return {"connect",
          {{no_such_name, "there is no such name"},
           {names_silent, "no name server answered"},
           {names_failed, "the name servers could not say, or none is set"},
           {nobody_answers, "nobody answers there"},
           {no_memory, "this machine has no socket or memory left for a connection"},
           {local_name, "names under .local are found on the local network, by mDNS, which was "
                        "not asked"},
           {no_cable, "this machine has no link: no cable is plugged in, or its other end is off"},
           {no_address, "this machine has no address: nobody on its network gave it one"},
           {no_name_server, "this machine was not told of any name server"},
           {not_running, "this machine's network does not run: the program that net::run was "
                         "given has ended, or not begun"}}};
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
  case connect_error::no_cable:
  case connect_error::no_address:
  case connect_error::no_name_server:
  case connect_error::not_running:
    return errc::network_unreachable;
  case connect_error::no_memory:
    break;
  }
  return errc::no_space;
}

namespace detail {

// What the network's own member says: the first that holds of not_running, no_cable, no_address
// and no_name_server. Null without the member, where asking costs nothing.
template <class Network>
[[nodiscard]] constexpr std::optional<connect_error> trouble_told(const Network& net) noexcept {
  if constexpr (requires {
                  { net.trouble() } noexcept -> std::same_as<std::optional<connect_error>>;
                })
    return net.trouble();
  else
    return std::nullopt;
}

} // namespace detail

// Why this machine reaches nobody just now: not_running, no_cable or no_address, from a network
// that knows it by a member `std::optional<connect_error> trouble() const noexcept`; null for any
// other. Who gives up on a peer asks it, so that the program hears of the cable and not that
// somebody took too long.
template <class Network>
[[nodiscard]] constexpr std::optional<connect_error> trouble_of(const Network& net) noexcept {
  const auto told = detail::trouble_told(net);
  return told == connect_error::no_name_server ? std::nullopt : told;
}

// Throws why names cannot be looked up on this network just now, when it is one that knows by a
// const member `raise_why_no_names()`, which returns when it knows of nothing (dns::over_tls has
// it: a name server's certificate has expired). Nothing for any other. For who looked a name up in
// vain, was told no such thing as "there is no such name", and has asked trouble_of first.
template <class Network>
constexpr void raise_why_no_names(const Network& net) {
  if constexpr (requires { net.raise_why_no_names(); })
    net.raise_why_no_names();
}

namespace detail {

// `found`, or the machine's own trouble when that explains it: not for a name that a server says
// does not exist.
template <class Network>
constexpr connect_error with_trouble(connect_error found, const Network& net) noexcept {
  switch (found) {
  case connect_error::names_silent:
  case connect_error::names_failed:
    return trouble_told(net).value_or(found);
  case connect_error::nobody_answers:
    return trouble_of(net).value_or(found);
  default:
    return found;
  }
}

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
  const connect_error found = with_trouble(why(made.status), net);
  if (found == connect_error::names_silent || found == connect_error::names_failed)
    raise_why_no_names(net);
  raise<connection_failure>(found);
}

// The network's own resolver, made at the first question for a name: it opens sockets and reads
// files, and an address as text needs none of that.
template <network Network>
class own_names {
public:
  explicit own_names(Network& net) noexcept : net_(&net) {}

  // As dns::connector asks. Throws: what the network's resolver does.
  task<dns::result> resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
    if (const auto v4 = io::parse_ipv4(host)) {
      std::array<std::byte, 4> bytes;
      store_be32(bytes.data(), v4->value);
      co_return given(dns::type_a, bytes, type);
    }
    if (const auto v6 = io::parse_ipv6(host))
      co_return given(dns::type_aaaa, std::as_bytes(std::span(v6->bytes)), type);
    if (!made_)
      made_.emplace(*net_);
    co_return co_await made_->names.resolve(host, type, stop);
  }

private:
  struct made {
    explicit made(Network& net) : names(net.resolver()) {}
    decltype(std::declval<Network&>().resolver()) names;
  };
  static dns::result given(std::uint16_t its, std::span<const std::byte> bytes,
                           std::uint16_t type) noexcept {
    dns::result out;
    out.type = type;
    out.code = its == type ? dns::status::ok : dns::status::no_data;
    if (its == type) {
      std::ranges::copy(bytes, out.addresses[0].begin());
      out.count = 1;
    }
    return out;
  }

  Network* net_;
  std::optional<made> made_;
};
template <network Network>
task<std::optional<typename Network::stream_type>>
connect_by_own_names(Network& net, std::string_view host, std::uint16_t port,
                     io::cancel_token stop) {
  own_names names(net);
  co_return co_await connect_or_stop(net, names, host, port, stop);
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
// nobody_answers, no_cable, no_address, no_name_server, not_running) and out_of_space
// (no_memory), all connect_error; in place of names_silent and names_failed what the network says
// of it (raise_why_no_names); what `names` throws.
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

// The same with the network's own resolver, which is there for this lookup alone and is not made
// for a `host` that is an address: for who connects seldom, or to a server that a person names.
template <network Network>
task<std::optional<typename Network::stream_type>>
connect(Network& net, std::string_view host, std::uint16_t port, io::cancel_token stop) {
  return detail::connect_by_own_names(net, host, port, stop);
}
template <network Network>
task<typename Network::stream_type> connect(Network& net, std::string_view host,
                                            std::uint16_t port) {
  return detail::never_stopped(detail::connect_by_own_names(net, host, port, {}));
}

} // namespace vtr::net
