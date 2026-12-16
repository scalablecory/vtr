// The simulated host's part for web::link_local (decision 0112), which
// <vtr/web/link_local.hpp> includes: the native part (<vtr/web_host/native_link_local.hpp>)
// on the environment's stack, keyed from its seed, told of each simulated lease by
// environment::address_changed, and its own changes told to every part that watches
// addresses (the bundle, <vtr/web/app.hpp>, points them there). The twin has no DHCP client:
// a lease lost to a conflict goes nowhere but the event, and the environment owns the
// device, so its ARP replies stay unicast (linklocal_stack_test checks the rewrite). Its
// counters are the environment's `link_local`.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/native_link_local.hpp>

namespace vtr::web::sim_host {

// The link-local part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<link_local, Context> : public web_host::native_link_local {
public:
  explicit option_part(const Context& context)
      : native_link_local(*context.env.stack, *context.env.ex,
                          context.template option<link_local>(), key(context.env)) {
    context.env.link_local = this;
  }

private:
  // A key of its own from the environment's seed.
  static random::key key(const environment& env) noexcept {
    return random::key{env.seed.k0 ^ 0x6c696e6b6c6f6361ull, env.seed.k1};
  }
};

} // namespace vtr::web::sim_host
