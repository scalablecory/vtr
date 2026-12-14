// The simulated host's part for web::mdns (decision 0104), which <vtr/web/mdns.hpp>
// includes: the native stack's responder (<vtr/web_host/native_mdns.hpp>) on the
// environment's stack, keyed from its seed, advertising the environment's port (and the
// HTTPS port with web::https). The simulated host's address is static: the responder reads
// it when it starts. Its counters are the environment's `mdns`.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/native_mdns.hpp>

namespace vtr::web::sim_host {

// The mDNS part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<mdns, Context> : public web_host::native_mdns<alloc::default_pool> {
public:
  explicit option_part(const Context& context)
      : web_host::native_mdns<alloc::default_pool>(
            *context.env.stack, *context.env.ex, context.template option<mdns>(), key(context.env),
            ports(context), vtr::default_frames) {
    context.env.mdns = &stats();
  }

  // The responder until `stop`, then its socket closed: the environment, which owns this,
  // goes after the simulated stack.
  vtr::task<void> run(io::cancel_token stop) {
    co_await web_host::native_mdns<alloc::default_pool>::run(stop);
    close();
  }

private:
  // A key of its own from the environment's seed (the resolver takes the seed as is).
  static random::key key(const environment& env) noexcept {
    return random::key{env.seed.k0 ^ 0x6d646e735f6b6579ull, env.seed.k1};
  }
  static web_host::served_ports ports(const Context& context) noexcept {
    web_host::served_ports served{.http = context.env.port};
    if constexpr (Context::secure)
      served.https = context.template option<https>().port;
    return served;
  }
};

} // namespace vtr::web::sim_host
