// IPv6 after the cable was out: the routers are asked again (RFC 4861 6.3.7: an interface that
// works again after a failure), in case the machine is on another link now. Linked only by a call
// of ask_routers_again.
#include <algorithm>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

namespace {

// What the routers told holds until `until`, unless they repeat it: then each gets its time
// again (v6_on_prefix, on_ra).
void shorten(v6::view& tables, time::instant until) noexcept {
  for (auto& a : tables.addresses)
    if (a.state != v6::address_state::unused && a.autoconfigured)
      a.valid_until = std::min(a.valid_until, until);
  for (auto& p : tables.prefixes)
    p.until = std::min(p.until, until);
  for (auto& r : tables.routers)
    r.until = std::min(r.until, until);
  for (auto& n : tables.neighbors) // still there, or not (RFC 4861 7.3.3)
    if (n.state == v6::nud::reachable) {
      n.state = v6::nud::stale;
      n.timer = time::instant::max();
    }
}

// All that was learnt of the link, but for addresses and groups.
void forget_link(v6::view& tables) noexcept {
  std::ranges::fill(tables.prefixes, v6::prefix{});
  std::ranges::fill(tables.routers, v6::router{});
  std::ranges::fill(tables.neighbors, v6::neighbor{});
  std::ranges::fill(tables.destinations, v6::destination{});
  for (auto& p : tables.pending)
    p.frame.reset();
  v6::state& known = *tables.s;
  known.hop_limit = v6::state{}.hop_limit;
  known.base_reachable_ms = v6::reachable_time_ms;
  known.retrans_ms = v6::retrans_timer_ms;
  known.link_mtu = 0;
  known.ra_seen = known.ra_managed = known.ra_other = false;
}

} // namespace

void stack::ask_routers_again(time::duration known_for) noexcept {
  if (!has_ipv6() || !v6v().s->started)
    return;
  v6::view link = v6v();
  const time::instant now = clock_.now();
  // The first message on a link waits a random time (RFC 4861 6.3.7, RFC 4862 5.4.2).
  const time::instant first = now + time::milliseconds(static_cast<std::int64_t>(rng_.below(1000)));
  const bool anew = known_for <= time::duration::zero();
  if (anew) {
    for (auto& a : link.addresses)
      if (a.state != v6::address_state::unused && a.autoconfigured)
        v6_remove_address(a);
    forget_link(link);
    v6_apply_path_mtu(nullptr);
    v6_mld_mode(false);
    // No router here knows of a group that is left meanwhile; they are told of those kept.
    for (auto& g : link.groups)
      if (g.leaving) {
        g = {};
      } else if (g.refs != 0 && reportable(g.group)) {
        g.reports_left = v6::mld_robustness;
        g.report_at = first;
      }
  } else {
    shorten(link, now + known_for);
  }
  // Each address is checked on a link that it was not on (RFC 4862 5.4), and so is one whose
  // check the cable may have interrupted.
  for (auto& a : link.addresses) {
    if (a.state == v6::address_state::unused || (!anew && a.state != v6::address_state::tentative))
      continue;
    // One that was somebody else's on the last link has left its group.
    if (a.state == v6::address_state::duplicate &&
        v6_join(io::ipv6_address::solicited_node(a.address), first) == nullptr)
      continue;
    a.state = v6::address_state::tentative;
    a.dad_left = cfg_.ipv6_dad_transmits;
    a.dad_at = first;
  }
  // Without a link-local address that may be used, the end of its check asks (v6_service).
  v6::state& asking = *link.s;
  const bool may_ask = !ipv6_link_local().is_any();
  asking.rs_left = may_ask ? v6::max_rtr_solicitations : 0;
  asking.rs_at = may_ask ? first : time::instant::max();
  v6_addresses_changed();
  if (anew && asking.flags_hook != nullptr)
    asking.flags_hook(asking.flags_ctx);
  recompute_deadline();
}

} // namespace vtr::net
