// The parts that the server behind web::serve (vtr/web/detail/server.hpp) is put together from:
// what it is among those of other cores, and what stands in the place of each option that the
// program did not give, which costs it nothing.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/together.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

// What the servers of all cores at one port share: also a key and a password, where `Part` has a
// `for_all` for that.
template <class Part>
struct shares_nothing {};
template <class Part>
struct shared_of {
  using type = shares_nothing<Part>;
};
template <class Part>
  requires requires { typename Part::for_all; }
struct shared_of<Part> {
  using type = typename Part::for_all;
};
template <class Secured, class Guard>
struct all_servers : server_of_all {
  using server_of_all::server_of_all;
  [[no_unique_address]] typename shared_of<Secured>::type secured;
  [[no_unique_address]] typename shared_of<Guard>::type guard;
};
// One core's server in them, and what stands in its place in a program on one core.
template <class Secured, class Guard>
struct among_others {
  using shared = all_servers<Secured, Guard>;
  // Throws: invalid_argument (not_alike); out_of_space.
  template <class Listener>
  among_others(Listener& at, teller who, unsigned requests) try
      : all(at), mine(*all, who), most_requests(requests) {
  } catch (const vtr::invalid_argument&) {
    raise<invalid_argument>(cores_error::not_alike);
  }
  net::together<shared> all;
  core_of_server mine;
  unsigned most_requests; // of all cores together
};
struct alone {
  template <class Listener>
  alone(Listener&, teller, unsigned) noexcept {}
};

// The connections as they come, without web::https (whose end is in vtr/web/https.hpp), and
// what stands in the place of that option.
struct not_secured;
struct in_the_clear {
  static constexpr std::string_view scheme = "http";
  explicit in_the_clear(const not_secured&) noexcept {}
};
struct not_secured {
  using secured_by = in_the_clear;
};

// A server without web::found_as (vtr/web/found_as.hpp), and what stands in the place of that
// option.
struct not_named;
struct without_name {
  template <class Network>
  without_name(Network&, const not_named&, const place_served&) noexcept {}
};
struct not_named {
  template <class Network>
  using name_on = without_name;
};

// A server without a password (vtr/web/password.hpp), and what stands in the place of that option.
struct not_guarded;
struct open_to_all {
  explicit open_to_all(const not_guarded&) noexcept {}
};
struct not_guarded {
  using guarded_by = open_to_all;
};

// What web::h3 adds to a server whose connections `Secured` secures: its UDP port, and a handler
// over TCP that tells of it (vtr/web/detail/over_quic.hpp). Without it neither is there.
struct no_quic_port {
  static constexpr bool for_all = false;
  template <class Bind>
  no_quic_port(const web::limits&, std::uint16_t, Bind) noexcept {}
};
template <class Secured>
concept over_quic_too = requires { Secured::speaks_http3; };
template <class Secured, class Network>
struct beside_tcp {
  using port_type = no_quic_port;
  template <class Handler>
  using announced = Handler;
};
template <over_quic_too Secured, class Network>
struct beside_tcp<Secured, Network> {
  using port_type = typename Secured::template port_type<Network>;
  template <class Handler>
  using announced = typename Secured::template announced<Handler>;
};

} // namespace vtr::web::detail
