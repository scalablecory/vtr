// The simulated host's part for web::mdns (decision 0104), which <vtr/web/mdns.hpp>
// includes: the native stack's responder (<vtr/web_host/native_mdns.hpp>) on the
// environment's stack, keyed from its seed, advertising the environment's port (and the
// HTTPS port with web::https), its state changes reported to the event log with
// web::event_log. The responder reads the stack's address when it starts and again at each
// environment::address_changed (the simulated lease). Its counters are the environment's
// `mdns`.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/native_mdns.hpp>

namespace vtr::web::sim_host {

// The responder of the mDNS part over `Context`: with web::ipv6 in the set, the dual-stack
// one (AAAA beside A, told of each change of the usable IPv6 addresses); with a self-signed
// web::https, the name answered for goes to the HTTPS part (the set's watch_names).
template <class Context>
using mdns_part_base =
    web_host::native_mdns<alloc::default_pool, vtr::mdns::no_observer, reports_of<Context>,
                          Context::template has<ipv6>,
                          web_host::makes_identity<typename Context::https_type>>;

// The mDNS part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<mdns, Context> : public mdns_part_base<Context> {
public:
  explicit option_part(const Context& context)
      : mdns_part_base<Context>(*context.env.stack, *context.env.ex,
                                context.template option<mdns>(), key(context.env), ports(context),
                                vtr::default_frames) {
    context.env.mdns = &this->stats();
  }

  // The responder until `stop`, then its socket closed: the environment, which owns this,
  // goes after the simulated stack.
  vtr::task<void> run(io::cancel_token stop) {
    co_await mdns_part_base<Context>::run(stop);
    this->close();
  }

private:
  // A key of its own from the environment's seed (the resolver takes the seed as is).
  static random::key key(const environment& env) noexcept {
    return random::key{env.seed.k0 ^ 0x6d646e735f6b6579ull, env.seed.k1};
  }
  static web_host::served_ports ports(const Context& context) noexcept {
    web_host::served_ports served{.http = context.env.port};
    if constexpr (Context::secure)
      served.https = context.template option<typename Context::https_type>().port;
    return served;
  }
};

} // namespace vtr::web::sim_host
