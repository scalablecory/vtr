// The simulated host's part for web::h3 (decision 0125 item 8), which <vtr/web/h3.hpp>
// includes: the HTTPS part's HTTP/3 side (web_host::h3_side over the stack's UDP, dual-stack
// with web::ipv6, at https::port), its DRBG and QUIC keys from a source seeded by the
// environment's seed, so a twin's handshakes are the same in every run, its clock the
// executor's time. The option's own part holds nothing and refuses a set without
// web::https; the environment's `h3` gives the service's counters.
#pragma once

#include <vtr/web_host/host_https.hpp>
#include <vtr/web_host/https_h3.hpp>

namespace vtr::web::sim_host {

// The socket web::h3 serves on in a set over `Context`.
template <class Context>
using h3_socket_type =
    std::conditional_t<Context::dual, net::legacy::udp6_socket, net::legacy::udp_socket>;

// What the HTTP/3 side's entropy and clock are: before it, which reads both.
struct h3_sources {
  explicit h3_sources(const environment& env) noexcept
      : entropy(env.seed.k0 ^ env.seed.k1 ^ 0x6874747033717569ull), clock{env.ex} {}
  random::seeded_source entropy; // the DRBG's (reseeds included) and QUIC's connection IDs
  web_host::uptime_clock<exec::executor> clock;
};

// The HTTPS part's HTTP/3 side (the header comment), bound at https::port when built.
template <class Context>
struct sim_h3_side : h3_sources, web_host::h3_side<h3_socket_type<Context>, exec::executor> {
  using base = web_host::h3_side<h3_socket_type<Context>, exec::executor>;
  using https_type = typename Context::https_type;

  template <class Part>
  sim_h3_side(const Context& context, const Part& part) noexcept
      : h3_sources(context.env),
        base(credentials(context, part), random::entropy_ref(entropy), tls::clock_ref(clock),
             context.template option<web::h3>(), context.template option<https_type>().port,
             Context::template has<web::h2>) {
    const std::uint16_t port = context.template option<https_type>().port;
    if constexpr (Context::dual) {
      if (auto bound = net::legacy::udp6_bind(*context.env.stack, port))
        this->socket.emplace(std::move(*bound));
    } else {
      if (auto bound = net::legacy::udp_bind(*context.env.stack, port))
        this->socket.emplace(std::move(*bound));
    }
    context.env.h3 = &this->service.stats();
  }
  sim_h3_side(const sim_h3_side&) = delete;
  sim_h3_side& operator=(const sim_h3_side&) = delete;

  // The option's credentials, or the HTTPS part's self-signed identity's.
  template <class Part>
  static tls_credentials credentials(const Context& context, const Part& part) noexcept {
    if constexpr (https_type::self_signed) {
      (void)context;
      return part.identity()->credentials();
    } else {
      (void)part;
      return context.template option<https_type>().credentials;
    }
  }
};

// With web::h3: the HTTPS part holds a sim_h3_side.
template <class Context>
struct h3_side_of<Context, true> {
  using type = sim_h3_side<Context>;
  template <class Part>
  static type make(const Context& context, const Part& part) noexcept {
    return type(context, part);
  }
};

// web::h3's part (the header comment).
template <class Context>
class option_part<h3, Context> {
public:
  static_assert(Context::secure, "web::h3 needs web::https in the same set");
  explicit option_part(const Context&) noexcept {}
};

} // namespace vtr::web::sim_host
