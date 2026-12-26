// IPv6 on a cable that goes out and comes back. While it is out no address is checked and no
// router asked, since nobody hears it. Then the routers are asked again (RFC 4861 6.3.7: an
// interface that works again after a failure), in case the machine is on another link now. Linked
// only by a call of look_at_link or ask_routers_again.
#include <algorithm>
#include <utility>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

namespace {

// Longer than all tries of a link-local address take (RFC 7217 6), each a random second and one
// for its check.
constexpr time::duration all_checks_within = time::seconds(20);

// Each end of something that the routers told.
void each_end(v6::view& tables, auto&& visit) noexcept {
  for (auto& a : tables.addresses)
    if (a.state != v6::address_state::unused && a.autoconfigured)
      visit(a.valid_until);
  for (auto& p : tables.prefixes)
    if (p.length != 0)
      visit(p.until);
  for (auto& r : tables.routers)
    if (!r.ip.is_any())
      visit(r.until);
}

// What no router has repeated yet holds for its whole time from `now` on again: that runs only
// while the cable is in. Never longer than a router had said.
void prolong(v6::view& tables, time::instant now, v6::link_watch& kept) noexcept {
  if (kept.known_until == time::instant{})
    return;
  const time::instant until = now + kept.known_for;
  each_end(tables, [&](time::instant& end) {
    if (end == kept.known_until)
      end = std::max(end, std::min(until, kept.told_until));
  });
  kept.known_until = until;
}

// What the routers told holds for `known_for`, unless they repeat it: then each gets its time
// again (v6_on_prefix, on_ra).
void shorten(v6::view& tables, time::instant now, time::duration known_for,
             v6::link_watch& kept) noexcept {
  kept.known_for = known_for;
  prolong(tables, now, kept);
  const time::instant until = now + known_for;
  time::instant told = time::instant::max();
  each_end(tables, [&](time::instant& end) {
    told = std::min(told, end == kept.known_until ? kept.told_until : std::max(end, until));
    end = std::min(end, until);
  });
  kept.known_until = until;
  kept.told_until = told;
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

void count_questions(const v6::state& s, time::instant now, v6::link_watch& kept) noexcept {
  if (s.st.router_solicitations_sent == kept.asked)
    return;
  kept.asked = s.st.router_solicitations_sent;
  kept.asked_at = now;
}

// Asks the routers, `first` at the soonest: three times at most since the cable was put in, and
// never within RTR_SOLICITATION_INTERVAL of the last time (RFC 4861 6.3.7). Without a link-local
// address that may be used, after its check.
void plan_questions(v6::view& tables, time::instant first, std::uint8_t transmits,
                    const v6::link_watch& kept) noexcept {
  v6::state& s = *tables.s;
  const v6::address_slot* own = nullptr;
  for (const auto& a : tables.addresses)
    if (a.address.is_link_local() && (a.usable() || a.state == v6::address_state::tentative))
      own = &a;
  const auto asked = std::min<std::uint64_t>(kept.asked - kept.asked_in, v6::max_rtr_solicitations);
  s.rs_left = static_cast<std::uint8_t>(own != nullptr ? v6::max_rtr_solicitations - asked : 0);
  s.rs_at = time::instant::max();
  if (own == nullptr)
    return;
  const bool checked = own->usable();
  if (!checked) // each step may come a little late
    first += time::milliseconds(std::int64_t{transmits} * s.retrans_ms + 100);
  if (s.rs_left != 0)
    s.rs_at =
        kept.asked == 0 ? first : std::max(first, kept.asked_at + v6::rtr_solicitation_interval);
  else if (!checked) // so that the end of the check does not ask (v6_service: when nothing is
                     // planned)
    s.rs_at = first + all_checks_within;
}

} // namespace

void stack::look_at_link(bool in, v6::link_watch& kept) noexcept {
  if (!has_ipv6() || !v6v().s->started)
    return;
  v6::view link = v6v();
  const time::instant now = clock_.now();
  count_questions(*link.s, now, kept);
  kept.out = !in;
  if (in)
    return;
  prolong(link, now, kept);
  link.s->rs_left = 0;
  link.s->rs_at = time::instant::max();
  // A check takes longer than from one look to the next, whatever time a router gave for it.
  link.s->retrans_ms = v6::retrans_timer_ms;
  for (auto& a : link.addresses)
    if (a.state == v6::address_state::tentative) {
      a.dad_left = cfg_.ipv6_dad_transmits;
      a.dad_at = time::instant::max();
    }
  recompute_deadline();
}

void stack::ask_routers_again(time::duration known_for, v6::link_watch& kept) noexcept {
  if (!has_ipv6() || !v6v().s->started)
    return;
  v6::view link = v6v();
  const time::instant now = clock_.now();
  count_questions(*link.s, now, kept);
  if (std::exchange(kept.out, false))
    kept.asked_in = kept.asked;
  // The first message on a link waits a random time (RFC 4861 6.3.7, RFC 4862 5.4.2).
  const time::instant first = now + time::milliseconds(static_cast<std::int64_t>(rng_.below(1000)));
  const bool anew = known_for <= time::duration::zero();
  if (anew) {
    for (auto& a : link.addresses)
      if (a.state != v6::address_state::unused && a.autoconfigured)
        v6_remove_address(a);
    forget_link(link);
    kept.known_until = {};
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
    shorten(link, now, known_for, kept);
  }
  // Each address is checked on a link that it was not on (RFC 4862 5.4), and so is one whose
  // check the cable has interrupted, its group's report included (5.4.2).
  for (auto& a : link.addresses) {
    if (a.state == v6::address_state::unused || (!anew && a.state != v6::address_state::tentative))
      continue;
    const io::ipv6_address group = io::ipv6_address::solicited_node(a.address);
    // One that was somebody else's on the last link has left its group.
    if (a.state == v6::address_state::duplicate && v6_join(group, first) == nullptr)
      continue;
    a.state = v6::address_state::tentative;
    a.dad_left = cfg_.ipv6_dad_transmits;
    a.dad_at = first;
    for (auto& g : link.groups)
      if (g.refs != 0 && g.group == group) {
        g.reports_left = v6::mld_robustness;
        g.report_at = first;
      }
  }
  plan_questions(link, first, cfg_.ipv6_dad_transmits, kept);
  v6_addresses_changed();
  if (anew && link.s->flags_hook != nullptr)
    link.s->flags_hook(link.s->flags_ctx);
  recompute_deadline();
}

} // namespace vtr::net
