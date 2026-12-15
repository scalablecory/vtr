// The simulated host's part for web::ipv6 (decision 0108 item 29), which <vtr/web/ipv6.hpp>
// includes: DHCPv6 and the address watch (<vtr/web_host/native_ipv6.hpp>) on the
// environment's stack, which the twin built with IPv6 (net::stack_limits::ipv6_addresses;
// the part panics otherwise), keyed from the environment's seed. The set gives its view to
// the parts that read it (the NTP part's DNS servers, the status line) and tells those that
// watch of each change (the mDNS part's AAAA records); with web::event_log each change is
// logged. The environment's `ipv6` and `dhcp6` show the view and the client's counters.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/native_ipv6.hpp>

namespace vtr::web::sim_host {

// The watch and DHCPv6 of the IPv6 part over `Context`.
template <class Context>
using ipv6_part_base =
    web_host::native_ipv6<alloc::default_pool, web_host::no_ipv6_observer, reports_of<Context>>;

// The IPv6 part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<ipv6, Context> : public ipv6_part_base<Context> {
public:
  explicit option_part(const Context& context)
      : ipv6_part_base<Context>(*context.env.stack, *context.env.ex, key(context.env),
                                vtr::default_frames) {
    context.env.ipv6 = &this->view();
    context.env.dhcp6 = &this->dhcp6_stats();
  }

  // DHCPv6 and the watch until `stop`, then the socket closed: the environment, which owns
  // this, goes after the simulated stack.
  vtr::task<void> run(io::cancel_token stop) {
    co_await ipv6_part_base<Context>::run(stop);
    this->close();
  }

private:
  // A key of its own from the environment's seed.
  static random::key key(const environment& env) noexcept {
    return random::key{env.seed.k0 ^ 0x646863707636ull, env.seed.k1};
  }
};

} // namespace vtr::web::sim_host
