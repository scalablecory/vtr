// The stack's IPv6 side (decision 0043): input and acceptance, neighbor discovery (RFC
// 4861), address autoconfiguration with duplicate address detection (RFC 4862) and RFC
// 7217 interface identifiers, MLDv2 reports (RFC 3810), ICMPv6 echo (RFC 4443), and the
// output path through neighbor resolution. Reached only through the IPv6 hooks, so a
// stack without IPv6 links none of it.
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;
namespace nd = ip::icmp6::nd;

namespace {
constexpr std::uint64_t purpose_frag = 0x66726167; // "frag"
constexpr std::uint64_t purpose_flow = 0x666c6f77; // "flow"
constexpr io::ipv6_address link_local_prefix =
    io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0);
constexpr io::ipv6_address all_nodes6 = io::ipv6_address::all_nodes();
constexpr io::ipv6_address all_routers6 = io::ipv6_address::all_routers();

time::instant after_ms(time::instant now, std::uint32_t ms) noexcept {
  return now + time::milliseconds(ms);
}
// A lifetime in seconds from now; 0xffffffff is forever (RFC 4861 4.6.2).
time::instant lifetime(time::instant now, std::uint32_t seconds) noexcept {
  return seconds == 0xffffffffu ? time::instant::max() : now + time::seconds(seconds);
}
bool reportable(const io::ipv6_address& g) noexcept {
  // RFC 3810 6: never all-nodes, nor interface-local or reserved scopes.
  return g != all_nodes6 && g.multicast_scope() > 1;
}
} // namespace

// --- hooks ------------------------------------------------------------------------------------
void stack::hook_v6_input(stack& s, vtr::lease& frame, std::span<const std::byte> p,
                          bool l2_multicast) noexcept {
  s.on_ipv6(frame, p, l2_multicast);
}
void stack::hook_v6_service(stack& s, time::instant now) noexcept { s.v6_service(now); }
time::instant stack::hook_v6_deadline(stack& s) noexcept { return s.v6_deadline(); }
void stack::hook_v6_start(stack& s) noexcept { s.v6_start(); }

// --- public -----------------------------------------------------------------------------------
std::span<const v6::address_slot> stack::ipv6_addresses() noexcept {
  return hooks_->v6_tables ? std::span<const v6::address_slot>(v6v().addresses)
                           : std::span<const v6::address_slot>{};
}
std::span<const v6::neighbor> stack::ipv6_neighbors() noexcept {
  return hooks_->v6_tables ? std::span<const v6::neighbor>(v6v().neighbors)
                           : std::span<const v6::neighbor>{};
}
std::span<const v6::router> stack::ipv6_routers() noexcept {
  return hooks_->v6_tables ? std::span<const v6::router>(v6v().routers)
                           : std::span<const v6::router>{};
}
const v6::stats* stack::ipv6_stats() noexcept { return hooks_->v6_tables ? &v6v().s->st : nullptr; }
std::uint8_t stack::ipv6_hop_limit() noexcept { return hooks_->v6_tables ? v6v().s->hop_limit : 0; }
stack::nd_times stack::ipv6_nd_times() noexcept {
  if (!hooks_->v6_tables)
    return {};
  const auto& s = *v6v().s;
  return {s.base_reachable_ms, s.reachable_ms, s.retrans_ms};
}
std::uint16_t stack::ipv6_link_mtu() noexcept {
  if (!hooks_->v6_tables)
    return 0;
  const std::uint16_t m = v6v().s->link_mtu;
  return m != 0 && m < caps_.mtu ? m : caps_.mtu;
}
std::uint16_t stack::ipv6_path_mtu(const io::ipv6_address& dst) noexcept {
  return hooks_->v6_tables ? v6_path_mtu(dst) : 0;
}

bool stack::add_ipv6_address(const io::ipv6_address& a, std::uint8_t prefix_length) noexcept {
  if (!hooks_->v6_tables || a.is_multicast() || a.is_any() || prefix_length > 128)
    return false;
  return v6_add_address(a, prefix_length, false, time::instant::max(), time::instant::max(), false);
}

bool stack::set_ipv6_address(const io::ipv6_address& a, std::uint8_t prefix_length,
                             time::instant preferred_until, time::instant valid_until) noexcept {
  if (!hooks_->v6_tables || a.is_multicast() || a.is_any() || a.is_link_local() ||
      prefix_length > 128 || preferred_until > valid_until)
    return false;
  if (auto* s = v6_find_address(a)) {
    if (s->autoconfigured || s->state == v6::address_state::duplicate)
      return false; // SLAAC's, or refused by DAD
    s->preferred_until = preferred_until;
    s->valid_until = valid_until;
    if (s->usable())
      s->state = clock_.now() < preferred_until ? v6::address_state::preferred
                                                : v6::address_state::deprecated;
    recompute_deadline();
    return true;
  }
  return v6_add_address(a, prefix_length, false, preferred_until, valid_until, false);
}

bool stack::remove_ipv6_address(const io::ipv6_address& a) noexcept {
  if (!hooks_->v6_tables || a.is_link_local())
    return false;
  auto* s = v6_find_address(a);
  if (!s)
    return false;
  v6_remove_address(*s);
  return true;
}

const v6::address_slot* stack::find_ipv6_address(const io::ipv6_address& a) noexcept {
  return hooks_->v6_tables ? v6_find_address(a) : nullptr;
}

router_flags6 stack::ipv6_router_flags() noexcept {
  if (!hooks_->v6_tables)
    return {};
  const auto& s = *v6v().s;
  return {s.ra_seen, s.ra_managed, s.ra_other};
}

void stack::set_router_flags_hook(void (*fn)(void* ctx) noexcept, void* ctx) noexcept {
  if (!hooks_->v6_tables)
    return;
  auto& s = *v6v().s;
  s.flags_hook = fn;
  s.flags_ctx = ctx;
}

io::ipv6_address stack::ipv6_link_local() noexcept {
  if (!hooks_->v6_tables)
    return {};
  for (const auto& a : v6v().addresses)
    if (a.usable() && a.address.is_link_local())
      return a.address;
  return {};
}

io::ipv6_address stack::ipv6_source_for(const io::ipv6_address& dst) noexcept {
  if (!hooks_->v6_tables)
    return {};
  // One interface: rule 1 (the destination itself), rule 2 (matching scope: link-local for
  // link-local and link-scope multicast, global otherwise), rule 3 (avoid deprecated),
  // then rule 8's longest matching prefix in effect by preferring an on-prefix address.
  const bool link_scope = dst.is_link_local() || (dst.is_multicast() && dst.multicast_scope() <= 2);
  // A link-local source does not leave the link (RFC 4291 2.5.6: routers do not forward
  // it): a destination beyond a router needs a wider address, or there is none to use.
  const bool off_link = !link_scope && !dst.is_multicast() && v6_next_hop(dst) != dst;
  const v6::address_slot* best = nullptr;
  auto score = [&](const v6::address_slot& a) {
    int s = 0;
    if (a.address == dst)
      s += 1000;
    if (a.address.is_link_local() == link_scope)
      s += 100;
    if (a.state == v6::address_state::preferred)
      s += 10;
    if (!a.address.is_link_local() && a.address.matches(dst, a.prefix_length))
      s += 1;
    return s;
  };
  for (const auto& a : v6v().addresses)
    if (a.usable() && !(off_link && a.address.is_link_local()) &&
        (!best || score(a) > score(*best)))
      best = &a;
  return best ? best->address : io::ipv6_address{};
}

bool stack::join_group6(const io::ipv6_address& g) noexcept {
  if (!hooks_->v6_tables || !g.is_multicast())
    return false;
  auto v = v6v();
  // The application's joins are counted apart from the addresses' own (solicited-node)
  // joins, and hold at most `ipv6_groups` distinct groups: the rest of the table is the
  // addresses' (stack_limits). A group still sending its leave reports holds its entry, so
  // a join may find none free for a while: it is refused, not reported done.
  v6::group* mine = nullptr;
  std::size_t app = 0;
  for (auto& e : v.groups) {
    if (e.refs != 0 && e.group == g)
      mine = &e;
    if (e.app_refs != 0)
      ++app;
  }
  if (mine && mine->refs == 0xff)
    return false;
  if (!mine || mine->app_refs == 0) {
    if (app >= v.groups.size() - v.addresses.size()) {
      ++v.s->st.groups_full;
      return false;
    }
    if (!mine)
      mine = v6_join(g);
    else
      ++mine->refs;
    if (!mine) {
      ++v.s->st.groups_full;
      return false;
    }
    mine->app_refs = 1;
    return true;
  }
  ++mine->refs;
  ++mine->app_refs;
  return true;
}
void stack::leave_group6(const io::ipv6_address& g) noexcept {
  if (!hooks_->v6_tables)
    return;
  // Only a group the application joined: an address's own join stays.
  for (auto& e : v6v().groups)
    if (e.refs != 0 && e.group == g && e.app_refs != 0) {
      --e.app_refs;
      v6_leave(g);
      return;
    }
}

// --- start and addresses ----------------------------------------------------------------------
void stack::v6_start() noexcept {
  auto v = v6v();
  if (v.s->started)
    return;
  v.s->started = true;
  // The identifiers' key is ipv6_config::stable_secret (sized_stack), kept across restarts.
  v.s->frag_key = random::derive(cfg_.secret, purpose_frag);
  v.s->flow_key = random::derive(cfg_.secret, purpose_flow);
  v6_randomize_reachable();
  // RFC 4862 5.3: the link-local address from the identifier; its DAD waits a random
  // delay first (5.4.2), and router solicitation follows it (RFC 4861 6.3.7).
  (void)v6_add_stable(link_local_prefix, 0, false, time::instant::max(), time::instant::max(),
                      true);
}

bool stack::v6_add_stable(const io::ipv6_address& prefix, std::uint8_t counter, bool autoconf,
                          time::instant preferred_until, time::instant valid_until,
                          bool delay_first) noexcept {
  std::uint8_t c = counter;
  const io::ipv6_address a = v6_interface_id(prefix, c);
  if (!v6_add_address(a, 64, autoconf, preferred_until, valid_until, delay_first))
    return false;
  v6::address_slot* s = v6_find_address(a);
  s->stable = true;
  s->dad_counter = c;
  return true;
}

void stack::v6_dad_failed(v6::address_slot& a) noexcept {
  auto& s = *v6v().s;
  ++s.st.dad_duplicates;
  v6_leave(io::ipv6_address::solicited_node(a.address));
  a.state = v6::address_state::duplicate;
  a.dad_at = time::instant::max();
  // RFC 7217 6: an address from a stable identifier is tried again with the next
  // DAD_Counter, after a random delay of up to IDGEN_DELAY, at most IDGEN_RETRIES times
  // (then the duplicate stays, unused, until its valid lifetime ends). The new address
  // takes the slot; with no room for its group the duplicate stays instead.
  if (!a.stable || a.dad_counter >= v6::idgen_retries)
    return;
  const v6::address_slot old = a;
  a = {};
  io::ipv6_address prefix = old.address;
  for (int i = 8; i < 16; ++i)
    prefix.bytes[i] = 0;
  if (!v6_add_stable(prefix, static_cast<std::uint8_t>(old.dad_counter + 1), old.autoconfigured,
                     old.preferred_until, old.valid_until, true))
    a = old;
}

void stack::v6_randomize_reachable() noexcept {
  // RFC 4861 6.3.2: uniformly between 0.5 and 1.5 times the base.
  auto& s = *v6v().s;
  s.reachable_ms =
      s.base_reachable_ms / 2 + static_cast<std::uint32_t>(rng_.below(s.base_reachable_ms + 1));
  s.reachable_until = clock_.now() + v6::reachable_redraw;
  note_deadline(s.reachable_until);
}

io::ipv6_address stack::v6_interface_id(const io::ipv6_address& prefix,
                                        std::uint8_t& counter) noexcept {
  // RFC 7217 5: F(Prefix, Net_Iface, Network_ID, DAD_Counter, secret_key), here SipHash
  // keyed by the stable secret (ipv6_config) over the prefix, the MAC and the counter; the
  // low 64 bits of the address. Reserved identifiers (RFC 5453: zero, the subnet anycast
  // range) take the next counter (`counter` is left at the one used).
  for (std::uint8_t& c = counter;; ++c) {
    std::byte m[8 + 6 + 1];
    for (int i = 0; i < 8; ++i)
      m[i] = std::byte{prefix.bytes[i]};
    for (int i = 0; i < 6; ++i)
      m[8 + i] = std::byte{cfg_.mac.bytes[i]};
    m[14] = std::byte{c};
    const std::uint64_t h = random::siphash24(v6v().s->iid_key, m);
    io::ipv6_address a = prefix;
    for (int i = 0; i < 8; ++i)
      a.bytes[8 + i] = static_cast<std::uint8_t>(h >> (56 - 8 * i));
    const bool zero = (h == 0);
    const bool anycast = (h >> 8) == 0xfdffffffffffffull && (h & 0xff) >= 0x80;
    if (!zero && !anycast)
      return a;
  }
}

v6::address_slot* stack::v6_find_address(const io::ipv6_address& a) noexcept {
  for (auto& s : v6v().addresses)
    if (s.state != v6::address_state::unused && s.address == a)
      return &s;
  return nullptr;
}

bool stack::v6_add_address(const io::ipv6_address& a, std::uint8_t prefix_length, bool autoconf,
                           time::instant preferred_until, time::instant valid_until,
                           bool delay_first) noexcept {
  if (v6_find_address(a))
    return false;
  for (auto& s : v6v().addresses) {
    if (s.state != v6::address_state::unused)
      continue;
    const time::instant now = clock_.now();
    const std::uint8_t dad = cfg_.ipv6_dad_transmits;
    // Without detection (no transmissions) the address is usable at the next step. With a
    // delay (the interface's first message, or an address from a multicast advertisement:
    // 5.4.2), joining the solicited-node group waits for it too: its report goes just
    // before the first solicitation (v6_service sends reports first).
    const time::instant dad_at = delay_first && dad > 0
                                     ? now + time::milliseconds(static_cast<std::int64_t>(
                                                 rng_.below(1000))) // MAX_RTR_SOLICITATION_DELAY
                                     : now;
    // The solicited-node group first: without it the address could neither defend itself
    // nor see another node's DAD (RFC 4862 5.4.3). The table keeps an entry per address,
    // but a group sending its leave reports may hold one for a moment.
    if (!v6_join(io::ipv6_address::solicited_node(a), dad_at)) {
      ++v6v().s->st.groups_full;
      return false;
    }
    s = {};
    s.address = a;
    s.prefix_length = prefix_length;
    s.state = v6::address_state::tentative;
    s.autoconfigured = autoconf;
    s.preferred_until = preferred_until;
    s.valid_until = valid_until;
    s.dad_left = dad;
    s.dad_at = dad_at;
    // RFC 7527 4.1: a nonce in the solicitations tells our own, looped back, from another's;
    // unpredictable, keyed by the per-boot secret.
    std::byte m[17];
    std::memcpy(m, a.bytes.data(), 16);
    m[16] = std::byte{'n'};
    s.nonce = random::siphash24(v6v().s->frag_key, m) & 0xffffffffffffull;
    note_deadline(s.dad_at);
    return true;
  }
  return false;
}

void stack::v6_remove_address(v6::address_slot& a) noexcept {
  // A duplicate left its group when DAD condemned it.
  if (a.state != v6::address_state::duplicate)
    v6_leave(io::ipv6_address::solicited_node(a.address));
  const io::ipv6_address gone = a.address;
  a = {};
  // RFC 4862 5.5.4: an invalid address is not used as a source again; the connections
  // using it end (they could only time out: nothing reaches them at it any more).
  if (hooks_->v6_tcp_address_removed)
    hooks_->v6_tcp_address_removed(*this, gone);
}

// --- groups (MLDv2) ---------------------------------------------------------------------------
v6::group* stack::v6_join(const io::ipv6_address& g, time::instant report_at) noexcept {
  auto v = v6v();
  for (auto& e : v.groups)
    if (e.refs != 0 && e.group == g) {
      if (e.refs == 0xff)
        return nullptr;
      ++e.refs;
      return &e;
    }
  // A group still reporting its leave takes the join in the same entry: the new change is
  // reported at once and its count starts again (RFC 3810 6.1).
  v6::group* slot = nullptr;
  for (auto& e : v.groups)
    if (e.leaving && e.group == g)
      slot = &e;
  for (auto& e : v.groups)
    if (!slot && e.refs == 0 && !e.leaving)
      slot = &e;
  if (!slot)
    return nullptr;
  *slot = {};
  slot->group = g;
  slot->refs = 1;
  if (reportable(g)) { // unsolicited state-change reports (RFC 3810 6.1)
    slot->reports_left = v6::mld_robustness;
    slot->report_at = report_at == time::instant::max() ? clock_.now() : report_at;
    note_deadline(slot->report_at);
  }
  return slot;
}

void stack::v6_leave(const io::ipv6_address& g) noexcept {
  auto& s = *v6v().s;
  for (auto& e : v6v().groups)
    if (e.refs != 0 && e.group == g) {
      if (--e.refs != 0)
        return;
      if (e.query_sources) // no listening state, no answer to a query (6.3)
        s.query_source_count = 0;
      if (reportable(g)) {
        // Keep the entry for its leave report (it no longer accepts the group); a pending
        // join report gives way to it, the count starting again (6.1).
        e.leaving = true;
        e.query_at = time::instant::max();
        e.query_sources = false;
        e.reports_left = v6::mld_robustness;
        e.report_at = clock_.now();
        note_deadline(e.report_at);
      } else {
        e = {};
      }
      return;
    }
}

void stack::v6_report(std::span<const io::ipv6_address> groups, std::uint8_t record_type) noexcept {
  auto& s = *v6v().s;
  const io::ipv6_address src = ipv6_link_local(); // any() while DAD runs (RFC 3810 5.2.13)
  if (s.v1_mode) {
    // MLDv1 compatibility (RFC 3810 8.2.1): a report (or Done) per group.
    for (const auto& g : groups) {
      std::byte m[24]{};
      const bool done = record_type == icmp6::mld::change_to_include;
      m[0] = std::byte{done ? icmp6::type::mld_v1_done : icmp6::type::mld_v1_report};
      ip::v6::write_address(m + 8, g);
      if (src.is_any())
        continue; // MLDv1 has no report from the unspecified address
      ++s.st.mld_reports;
      (void)send_icmp6(m, src, done ? all_routers6 : g, 1, true);
    }
    return;
  }
  constexpr std::size_t per = 32; // records in one report, well within a frame
  for (std::size_t i = 0; i < groups.size(); i += per) {
    const std::size_t n = std::min(per, groups.size() - i);
    std::byte m[8 + per * icmp6::mld::record_size];
    std::size_t len = icmp6::mld::write_report_header(m, static_cast<std::uint16_t>(n));
    for (std::size_t k = 0; k < n; ++k)
      len += icmp6::mld::write_record(m + len, record_type, groups[i + k]);
    ++s.st.mld_reports;
    (void)send_icmp6(std::span(m, len), src, icmp6::mld::all_mldv2_routers, 1, true);
  }
}

// Groups gathered for one kind of record, reported in batches of up to 32 records.
namespace {
struct record_batch {
  io::ipv6_address groups[32];
  std::size_t n = 0;
};
} // namespace

void stack::v6_send_reports(time::instant now) noexcept {
  auto v = v6v();
  auto& s = *v.s;
  record_batch joins, leaves, current;
  auto add = [&](record_batch& b, const io::ipv6_address& g, std::uint8_t type) {
    b.groups[b.n++] = g;
    if (b.n == std::size(b.groups)) {
      v6_report(std::span(b.groups, b.n), type);
      b.n = 0;
    }
  };
  // State changes: reports for the groups joining, others for those leaving.
  for (auto& e : v.groups) {
    if (e.refs == 0 && !e.leaving)
      continue;
    if (e.reports_left == 0 || now < e.report_at)
      continue;
    if (e.leaving)
      add(leaves, e.group, icmp6::mld::change_to_include);
    else
      add(joins, e.group, icmp6::mld::change_to_exclude);
    if (--e.reports_left == 0) {
      e.report_at = time::instant::max();
      if (e.leaving)
        e = {};
    } else { // the repeat, within the Unsolicited Report Interval (RFC 3810 6.1)
      e.report_at = now + time::milliseconds(static_cast<std::int64_t>(rng_.below(1000) + 1));
    }
  }
  if (joins.n)
    v6_report(std::span(joins.groups, joins.n), icmp6::mld::change_to_exclude);
  if (leaves.n)
    v6_report(std::span(leaves.groups, leaves.n), icmp6::mld::change_to_include);
  // Current state (5.2.12), every group listened to for a general query (6.3 rule 1);
  // a group's own, or the queried sources it listens to, for a specific one (rules 2, 3).
  // Every group here listens to all sources (EXCLUDE {}): IS_IN of the queried sources.
  const bool general = now >= s.general_report_at;
  if (general)
    s.general_report_at = time::instant::max();
  for (auto& e : v.groups) {
    const bool listening = e.refs != 0 && !e.leaving && reportable(e.group);
    const bool due = now >= e.query_at;
    if (due) {
      e.query_at = time::instant::max();
      if (listening && e.query_sources && !general && !s.v1_mode)
        v6_report_sources(e.group);
      else if (listening && !general)
        add(current, e.group, icmp6::mld::mode_is_exclude);
      if (e.query_sources)
        s.query_source_count = 0; // cleared once reported (6.3)
      e.query_sources = false;
    }
    if (general && listening)
      add(current, e.group, icmp6::mld::mode_is_exclude);
  }
  if (current.n)
    v6_report(std::span(current.groups, current.n), icmp6::mld::mode_is_exclude);
}

void stack::v6_report_sources(const io::ipv6_address& group) noexcept {
  auto& s = *v6v().s;
  std::byte m[8 + icmp6::mld::record_size + 16 * v6::query_source_capacity];
  std::size_t len = icmp6::mld::write_report_header(m, 1);
  len += icmp6::mld::write_record(m + len, icmp6::mld::mode_is_include, group,
                                  std::span(s.query_sources, s.query_source_count));
  ++s.st.mld_reports;
  (void)send_icmp6(std::span(m, len), ipv6_link_local(), icmp6::mld::all_mldv2_routers, 1, true);
}

void stack::on_mld_query(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto q = icmp6::mld::parse_query(h, msg);
  if (!q) {
    ++v.s->st.bad_icmp;
    return;
  }
  ++v.s->st.mld_queries;
  auto& s = *v.s;
  const time::instant now = clock_.now();
  if (q->v1) {
    // RFC 3810 8.2.1: MLDv1 mode until the Older Version Querier Present Timeout (9.12:
    // Robustness Variable times the last Query Interval, plus the Query Response Interval,
    // which an MLDv1 querier sends as the Maximum Response Delay).
    if (!s.v1_mode)
      v6_mld_mode(true);
    s.v1_querier_until =
        now + time::seconds(static_cast<std::int64_t>(s.mld_robustness) * s.mld_query_interval_s) +
        time::milliseconds(q->max_response_ms);
    note_deadline(s.v1_querier_until);
  } else {
    if (q->qrv != 0)
      s.mld_robustness = q->qrv;
    if (q->qqi_s != 0)
      s.mld_query_interval_s = q->qqi_s;
  }
  // Answer at a random time within the maximum response delay (RFC 3810 6.2).
  const std::uint32_t max_ms = q->max_response_ms ? q->max_response_ms : 1;
  const time::instant at = now + time::milliseconds(static_cast<std::int64_t>(rng_.below(max_ms)));
  // Rule 1: a general answer due sooner covers this query.
  if (s.general_report_at <= at)
    return;
  if (q->group.is_any()) { // rule 2
    if (s.v1_mode) {
      // MLDv1 (RFC 2710 4): each group's report has its own random delay, so another
      // listener's report can suppress it (on_mld_v1_report).
      for (auto& e : v.groups)
        if (e.refs != 0 && !e.leaving && reportable(e.group)) {
          const time::instant ge =
              now + time::milliseconds(static_cast<std::int64_t>(rng_.below(max_ms)));
          if (ge < e.query_at)
            e.query_at = ge;
          note_deadline(e.query_at);
        }
      return;
    }
    s.general_report_at = at;
    note_deadline(at);
    return;
  }
  v6::group* g = nullptr;
  for (auto& e : v.groups)
    if (e.refs != 0 && !e.leaving && e.group == q->group && reportable(e.group))
      g = &e;
  if (!g)
    return; // no listening state for it
  const bool pending = g->query_at != time::instant::max();
  const bool sourced = q->source_count() != 0;
  auto drop_sources = [&] {
    if (g->query_sources)
      s.query_source_count = 0;
    g->query_sources = false;
  };
  if (!sourced || (pending && !g->query_sources)) {
    // Rule 3 for a Multicast Address Specific Query; rule 4: the full current state.
    drop_sources();
  } else {
    // Rules 3 and 5: record the queried sources, merged with those pending.
    if (!pending)
      drop_sources();
    // The list is free unless another group's pending answer holds it (the count is
    // nonzero exactly while one does).
    const bool slot = g->query_sources || s.query_source_count == 0;
    bool fits = slot;
    if (slot) {
      for (std::size_t i = 0; i < q->source_count() && fits; ++i) {
        const io::ipv6_address src = q->source(i);
        bool known = false;
        for (std::size_t k = 0; k < s.query_source_count; ++k)
          known |= s.query_sources[k] == src;
        if (known)
          continue;
        if (s.query_source_count == v6::query_source_capacity)
          fits = false;
        else
          s.query_sources[s.query_source_count++] = src;
      }
    }
    if (fits) {
      g->query_sources = true;
    } else { // no room: the group's full current state answers (a superset of the sources)
      ++s.st.mld_query_sources_dropped;
      if (slot)
        s.query_source_count = 0;
      g->query_sources = false;
    }
  }
  if (at < g->query_at)
    g->query_at = at;
  note_deadline(g->query_at);
}

void stack::on_mld_v1_report(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  // RFC 2710 3, 4 (RFC 3810 8.2.1 makes it MLDv1 compatibility mode's behaviour): another
  // listener's report for a group stops our pending report of it; it covers us. Only in v1
  // mode: MLDv2 itself has no report suppression.
  if (msg.size() < 24 || h.hop_limit != 1 || !h.source.is_link_local()) {
    ++v.s->st.bad_icmp;
    return;
  }
  if (!v.s->v1_mode)
    return;
  const io::ipv6_address g = ip::v6::read_address(msg.data() + 8);
  for (auto& e : v.groups)
    if (e.refs != 0 && !e.leaving && e.group == g) {
      e.query_at = time::instant::max();
      e.reports_left = 0;
      e.report_at = time::instant::max();
    }
}

void stack::v6_mld_mode(bool v1) noexcept {
  // RFC 3810 8.2.1: a change of compatibility mode cancels pending responses and
  // retransmissions.
  auto v = v6v();
  v.s->v1_mode = v1;
  if (!v1)
    v.s->v1_querier_until = {};
  v.s->general_report_at = time::instant::max();
  v.s->query_source_count = 0;
  for (auto& e : v.groups) {
    e.query_at = time::instant::max();
    e.query_sources = false;
    e.reports_left = 0;
    e.report_at = time::instant::max();
    if (e.leaving)
      e = {};
  }
}

// --- input ------------------------------------------------------------------------------------
bool stack::v6_accepts(const io::ipv6_address& dst, bool for_nd) noexcept {
  auto v = v6v();
  if (dst.is_multicast()) {
    if (dst == all_nodes6)
      return true;
    for (const auto& e : v.groups)
      if (e.refs != 0 && e.group == dst)
        return true;
    return false;
  }
  for (const auto& a : v.addresses)
    if (a.address == dst && (a.usable() || (for_nd && a.state == v6::address_state::tentative)))
      return true;
  return false;
}

void stack::on_ipv6(vtr::lease& frame, std::span<const std::byte> p, bool l2_multicast) noexcept {
  auto v = v6v();
  const auto pk = ip::v6::parse(p);
  if (!pk) {
    ++v.s->st.bad_packets;
    return;
  }
  ++v.s->st.received;
  // A multicast source is invalid (RFC 4291 2.7); a unicast destination must not arrive in a
  // link-layer multicast frame.
  if (pk->h.source.is_multicast() || (l2_multicast && !pk->h.destination.is_multicast())) {
    ++v.s->st.not_for_us;
    return;
  }
  // The loopback address never appears on a link (RFC 4291 2.5.3), nor do packets to it.
  if (pk->h.source.is_loopback() || pk->h.destination.is_loopback()) {
    ++v.s->st.bad_source;
    return;
  }
  ip::v6::chain_error err;
  const auto c = ip::v6::walk(*pk, &err);
  // Tentative addresses take neighbor discovery only (RFC 4862 5.4).
  const bool for_nd =
      c && c->protocol == ip::v6::next::icmp6 && c->upper.size() >= 1 &&
      (std::to_integer<std::uint8_t>(c->upper[0]) == icmp6::type::neighbor_solicitation ||
       std::to_integer<std::uint8_t>(c->upper[0]) == icmp6::type::neighbor_advertisement);
  if (!v6_accepts(pk->h.destination, for_nd)) {
    ++v.s->st.not_for_us;
    return;
  }
  if (!c) {
    ++v.s->st.parameter_problems;
    // An unrecognized option of action 10 is reported even to a group (RFC 8200 4.2; the
    // walk leaves `icmp` false for action 11 there).
    if (err.icmp)
      send_icmp6_error(icmp6::type::parameter_problem, err.code, err.pointer, *pk,
                       err.code == ip::v6::param::unrecognized_option);
    return;
  }
  if (c->protocol == ip::v6::next::fragment) {
    if (hooks_->v6_fragment)
      hooks_->v6_fragment(*this, *pk, *c);
    else
      ++v.s->st.fragments_dropped;
    return;
  }
  v6_dispatch(frame, *pk, *c, false);
}

void stack::v6_dispatch(vtr::lease& frame, const ip::v6::parsed& pk, const ip::v6::chain& c,
                        bool reassembled) noexcept {
  auto v = v6v();
  // The unspecified source names no node (RFC 4291 2.5.2: never a source but while a node
  // learns its address, which neighbor discovery and MLD use): nothing to answer or
  // connect to.
  if (pk.h.source.is_any() &&
      (c.protocol == ip::v6::next::udp || c.protocol == ip::v6::next::tcp)) {
    ++v.s->st.bad_source;
    return;
  }
  switch (c.protocol) {
  case ip::v6::next::icmp6:
    if (reassembled && c.upper.size() >= 1) {
      // RFC 6980 5: neighbor discovery in fragments is silently ignored.
      const auto t = std::to_integer<std::uint8_t>(c.upper[0]);
      if (t >= icmp6::type::router_solicitation && t <= icmp6::type::redirect) {
        ++v.s->st.nd_invalid;
        return;
      }
    }
    on_icmp6(pk, c.upper, c.router_alert);
    return;
  case ip::v6::next::udp:
    on_udp6(frame, pk, c.upper);
    return;
  case ip::v6::next::tcp:
    if (hooks_->v6_tcp_input) {
      hooks_->v6_tcp_input(*this, pk, c.upper);
      return;
    }
    break; // TCP left out of the composition: as any upper layer we do not take
  case ip::v6::next::none:
    return; // whatever follows is ignored (RFC 8200 4.7)
  default:  // ESP, AH
    break;
  }
  // RFC 8200 4: parameter problem code 1, pointing at the Next Header field that names it.
  ++v.s->st.unknown_next_header;
  send_icmp6_error(icmp6::type::parameter_problem, ip::v6::param::unrecognized_next_header,
                   c.next_header_field, pk);
}

void stack::on_icmp6(const ip::v6::parsed& pk, std::span<const std::byte> msg,
                     bool router_alert) noexcept {
  auto v = v6v();
  if (msg.size() < 4 || icmp6::verify(pk.h.source, pk.h.destination, msg) != 0) {
    ++v.s->st.bad_icmp;
    return;
  }
  switch (std::to_integer<std::uint8_t>(msg[0])) {
  case icmp6::type::echo_request: {
    if (msg.size() < icmp6::header_size || pk.h.source.is_any())
      return;
    // To a group: answer from our address for the source (RFC 4443 4.2).
    const io::ipv6_address src =
        pk.h.destination.is_multicast() ? ipv6_source_for(pk.h.source) : pk.h.destination;
    if (src.is_any())
      return;
    // The replies to one identifier are a flow of their own (RFC 6437 3); the request's
    // label is not copied (it is ignored on receipt, RFC 8200 3).
    const std::uint16_t id = load_be16(msg.data() + 4);
    // A request reassembled from fragments may not fit the path back: the reply, all its
    // data (RFC 4443 4.2), goes in fragments.
    if (const std::uint16_t mtu = v6_path_mtu(pk.h.source);
        ip::v6::header_size + msg.size() > mtu) {
      std::byte head[icmp6::header_size];
      std::memcpy(head, msg.data(), sizeof head);
      head[0] = std::byte{icmp6::type::echo_reply};
      head[2] = head[3] = std::byte{0};
      const auto body = msg.subspan(sizeof head);
      const auto len = static_cast<std::uint32_t>(msg.size());
      store_be16(head + 2, ip::checksum_fold(ip::checksum_add(
                               ip::checksum_add(ip::v6::pseudo_header_sum(src, pk.h.source,
                                                                          ip::v6::next::icmp6, len),
                                                head),
                               body)));
      ++v.s->st.echo_replies;
      (void)send_ipv6_fragments(ip::v6::next::icmp6, src, pk.h.source, v.s->hop_limit, head, body,
                                mtu, flow_label6(src, pk.h.source, ip::v6::next::icmp6, id, 0));
      return;
    }
    vtr::lease f = begin_ipv6(msg.size());
    if (f.empty())
      return;
    auto out = f.append(static_cast<std::uint32_t>(msg.size()));
    std::memcpy(out.data(), msg.data(), msg.size());
    out[0] = std::byte{icmp6::type::echo_reply};
    out[2] = out[3] = std::byte{0};
    icmp6::seal(src, pk.h.source, out);
    finish_ipv6(f, ip::v6::next::icmp6, src, pk.h.source, v.s->hop_limit, 0,
                flow_label6(src, pk.h.source, ip::v6::next::icmp6, id, 0));
    ++v.s->st.echo_replies;
    (void)send_ipv6(std::move(f), pk.h.source);
    return;
  }
  case icmp6::type::echo_reply: // to a waiting ping, if any (RFC 4443 4.2)
    if (!pk.h.source.is_any())
      echo_input(pk.h.source, msg);
    return;
  case icmp6::type::neighbor_solicitation:
    on_ns(pk.h, msg);
    return;
  case icmp6::type::neighbor_advertisement:
    on_na(pk.h, msg);
    return;
  case icmp6::type::router_advertisement:
    on_ra(pk.h, msg);
    return;
  case icmp6::type::redirect:
    on_redirect(pk.h, msg);
    return;
  case icmp6::type::mld_query:
    if (!router_alert) { // RFC 3810 6.2 (and RFC 2710 for MLDv1): dropped without it
      ++v.s->st.bad_icmp;
      return;
    }
    on_mld_query(pk.h, msg);
    return;
  case icmp6::type::mld_v1_report:
    if (router_alert)
      on_mld_v1_report(pk.h, msg);
    return;
  default:
    if (icmp6::is_error(std::to_integer<std::uint8_t>(msg[0]))) {
      ++v.s->st.errors_received;
      if (auto e = icmp6::parse_error(msg, pk.h.source))
        on_icmp6_error(*e);
      else
        ++v.s->st.errors_ignored;
    }
    return; // other informational messages: silently discarded (RFC 4443 2.4 (b))
  }
}

void stack::on_icmp6_error(const icmp6::error_info& e) noexcept {
  auto v = v6v();
  // About a packet we sent: from one of our addresses, quoting its upper header.
  if (!v6_find_address(e.original_source) || e.original_destination.is_multicast() ||
      e.transport.size() < 8) {
    ++v.s->st.errors_ignored;
    return;
  }
  const bool too_big = e.type == icmp6::type::packet_too_big;
  if (too_big)
    ++v.s->st.packet_too_big;
  if (e.protocol == ip::v6::next::tcp) {
    if (hooks_->v6_tcp_icmp_error && hooks_->v6_tcp_icmp_error(*this, e))
      return;
  } else if (e.protocol == ip::v6::next::udp) {
    const std::uint16_t sport = load_be16(e.transport.data());
    if (udp_slot* u = find_udp6(sport)) {
      if (too_big)
        v6_lower_path_mtu(e.original_destination, e.mtu, clock_.now());
      const auto idx = static_cast<std::size_t>(u - udps_.data());
      v.udp_errors[idx] = {e.original_destination, e.reporter};
      u->error = {e.type,
                  e.code,
                  {io::ipv4_address{}, load_be16(e.transport.data() + 2)},
                  {},
                  too_big ? v6_path_mtu(e.original_destination) : std::uint16_t{0}};
      u->has_error = true;
      return;
    }
  }
  // Any other packet of ours (an echo reply, a datagram from a closed port, ...): Packet
  // Too Big still lowers the estimate (RFC 8201 4). TCP's are the hook's, which checks the
  // quoted segment is in flight.
  if (too_big && e.protocol != ip::v6::next::tcp) {
    v6_lower_path_mtu(e.original_destination, e.mtu, clock_.now());
    return;
  }
  ++v.s->st.errors_ignored;
}

// --- path MTU (RFC 8201) ----------------------------------------------------------------------
v6::destination& stack::v6_destination(const io::ipv6_address& dst) noexcept {
  auto v = v6v();
  for (auto& e : v.destinations)
    if (e.in_use() && e.dst == dst)
      return e;
  v6::destination* d = nullptr;
  for (auto& e : v.destinations)
    if (!e.in_use()) {
      d = &e;
      break;
    }
  io::ipv6_address evicted{};
  if (!d) { // the oldest goes (a redirect: the next packet takes the router, which may
            // redirect again)
    d = &v.destinations[0];
    for (auto& e : v.destinations)
      if (e.expires < d->expires)
        d = &e;
    ++v.s->st.destinations_evicted;
    if (d->mtu != 0)
      evicted = d->dst;
  }
  *d = {};
  d->dst = dst;
  d->expires = clock_.now();
  if (!evicted.is_any())
    v6_apply_path_mtu(&evicted); // back to the link MTU; an error lowers it again
  return *d;
}

std::uint16_t stack::v6_path_mtu(const io::ipv6_address& dst) noexcept {
  const std::uint16_t link = ipv6_link_mtu();
  for (const auto& d : v6v().destinations)
    if (d.mtu != 0 && d.dst == dst)
      return std::min(d.mtu, link);
  return link;
}

void stack::v6_lower_path_mtu(const io::ipv6_address& dst, std::uint32_t mtu,
                              time::instant now) noexcept {
  auto v = v6v();
  // RFC 8201 4: never below the IPv6 minimum (a smaller report is a forgery or an IPv4
  // translator; RFC 8021 retired the atomic fragments it once asked for), never raised.
  if (mtu < ip::v6::minimum_mtu) {
    ++v.s->st.path_mtu_clamped;
    mtu = ip::v6::minimum_mtu;
  }
  if (mtu >= v6_path_mtu(dst))
    return;
  ++v.s->st.path_mtu_lowered;
  auto& d = v6_destination(dst);
  d.mtu = static_cast<std::uint16_t>(mtu);
  d.mtu_until = now + v6::path_mtu_age;
  v6_apply_path_mtu(&dst);
  recompute_deadline();
}

void stack::v6_apply_path_mtu(const io::ipv6_address* dst) noexcept {
  if (hooks_->v6_tcp_path_mtu) // UDP reads the estimate when it sends
    hooks_->v6_tcp_path_mtu(*this, dst);
}

// --- neighbor discovery -----------------------------------------------------------------------
v6::neighbor* stack::v6_neighbor(const io::ipv6_address& ip) noexcept {
  for (auto& n : v6v().neighbors)
    if (n.state != v6::nud::unused && n.ip == ip)
      return &n;
  return nullptr;
}

v6::neighbor& stack::v6_new_neighbor(const io::ipv6_address& ip, time::instant now) noexcept {
  auto v = v6v();
  v6::neighbor* slot = nullptr;
  for (auto& n : v.neighbors)
    if (n.state == v6::nud::unused) {
      slot = &n;
      break;
    }
  if (!slot) { // evict the least recently used, a resolution in progress last
    for (auto& n : v.neighbors)
      if (!slot || (n.state != v6::nud::incomplete &&
                    (slot->state == v6::nud::incomplete || n.used < slot->used)))
        slot = &n;
    ++v.s->st.neighbors_evicted;
    if (slot->state == v6::nud::incomplete)
      v6_flush_pending(slot->ip, nullptr);
  }
  *slot = {};
  slot->ip = ip;
  slot->used = now;
  return *slot;
}

void stack::v6_flush_pending(const io::ipv6_address& ip, const io::mac_address* mac) noexcept {
  for (auto& p : v6v().pending) {
    if (p.frame.empty() || p.next_hop != ip)
      continue;
    vtr::lease f = std::move(p.frame);
    if (!mac) {
      // RFC 4861 7.2.2: each packet that waited draws Destination Unreachable code 3; the
      // packets are ours, so the error goes to their upper layer as a received one would.
      ++v6v().s->st.pending_dropped;
      ++v6v().s->st.address_unreachable;
      const auto pkt = f.bytes().subspan(ethernet::header_size);
      std::array<std::byte, icmp6::header_size + 128> msg{};
      msg[0] = std::byte{icmp6::type::dest_unreachable};
      msg[1] = std::byte{icmp6::unreachable::address};
      const std::size_t quote = std::min(pkt.size(), msg.size() - icmp6::header_size);
      std::memcpy(msg.data() + icmp6::header_size, pkt.data(), quote);
      const auto m = std::span<const std::byte>(msg).first(icmp6::header_size + quote);
      if (auto e = icmp6::parse_error(m, ip::v6::read_address(pkt.data() + 8)))
        on_icmp6_error(*e);
      continue;
    }
    auto b = f.bytes();
    for (int i = 0; i < 6; ++i)
      b[i] = std::byte{mac->bytes[i]};
    (void)send_frame(std::move(f));
  }
}

void stack::send_ns(const io::ipv6_address& target, const io::ipv6_address& dst,
                    bool dad) noexcept {
  auto v = v6v();
  const io::ipv6_address src = dad ? io::ipv6_address{} : v6_solicit_source(target);
  if (!dad && src.is_any())
    return; // no address to solicit from yet
  std::byte m[32]{};
  std::optional<std::uint64_t> nonce; // enhanced DAD (RFC 7527 4.1)
  if (const v6::address_slot* a = dad ? v6_find_address(target) : nullptr)
    nonce = a->nonce;
  const std::size_t n = nd::write_ns(m, target, dad ? nullptr : &cfg_.mac, nonce);
  ++v.s->st.neighbor_solicitations_sent;
  (void)send_icmp6(std::span(m, n), src, dst, 255);
}

// A queue slot for a frame waiting on `hop` (RFC 4861 7.2.2): a free one; else the oldest
// frame of `hop` itself gives way (the newest replaces the oldest); else the oldest frame of
// the neighbor holding the most, if it holds more than one, so each neighbor resolving keeps
// at least one. Null when every frame belongs to a different neighbor, one each.
v6::pending_frame* stack::v6_pending_slot(const io::ipv6_address& hop) noexcept {
  auto v = v6v();
  v6::pending_frame* oldest_own = nullptr;
  for (auto& p : v.pending) {
    if (p.frame.empty())
      return &p;
    if (p.next_hop == hop && (!oldest_own || p.seq - oldest_own->seq > 0x80000000u))
      oldest_own = &p;
  }
  v6::pending_frame* victim = oldest_own;
  if (!victim) {
    std::size_t most = 1;
    for (auto& p : v.pending) {
      std::size_t n = 0;
      v6::pending_frame* oldest = nullptr;
      for (auto& q : v.pending)
        if (q.next_hop == p.next_hop) {
          ++n;
          if (!oldest || q.seq - oldest->seq > 0x80000000u)
            oldest = &q;
        }
      if (n > most) {
        most = n;
        victim = oldest;
      }
    }
  }
  if (victim) {
    victim->frame.reset();
    ++v.s->st.pending_dropped;
  }
  return victim;
}

io::ipv6_address stack::v6_solicit_source(const io::ipv6_address& hop) noexcept {
  for (const auto& p : v6v().pending) {
    if (p.frame.empty() || p.next_hop != hop)
      continue;
    const auto b = p.frame.bytes();
    if (b.size() < ethernet::header_size + ip::v6::header_size)
      continue;
    const io::ipv6_address src = ip::v6::read_address(b.data() + ethernet::header_size + 8);
    if (const v6::address_slot* a = v6_find_address(src); a && a->usable())
      return src;
  }
  return ipv6_source_for(hop);
}

void stack::send_rs() noexcept {
  auto v = v6v();
  const io::ipv6_address src = ipv6_link_local();
  std::byte m[16]{};
  const std::size_t n = nd::write_rs(m, src.is_any() ? nullptr : &cfg_.mac);
  ++v.s->st.router_solicitations_sent;
  (void)send_icmp6(std::span(m, n), src, all_routers6, 255);
}

void stack::on_ns(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto ns = nd::parse_ns(h, msg);
  if (!ns) {
    ++v.s->st.nd_invalid;
    return;
  }
  v6::address_slot* mine = v6_find_address(ns->target);
  if (!mine || mine->state == v6::address_state::duplicate)
    return; // not for one of our addresses
  if (mine->state == v6::address_state::tentative) {
    // RFC 4862 5.4.3: another node's DAD for the same address makes ours a duplicate; a
    // solicitation from a real address is for resolution and is not answered yet. Our own
    // solicitation, looped back by the link, carries our nonce (RFC 7527 4.2).
    if (h.source.is_any()) {
      if (ns->opts.nonce && *ns->opts.nonce == mine->nonce) {
        ++v.s->st.dad_looped_back;
        return;
      }
      v6_dad_failed(*mine);
    }
    return;
  }
  const time::instant now = clock_.now();
  if (h.source.is_any()) { // another node's DAD for our address: defend (RFC 4861 7.2.4)
    std::byte m[32]{};
    const std::size_t n = nd::write_na(m, ns->target, false, true, cfg_.mac);
    ++v.s->st.neighbor_advertisements_sent;
    (void)send_icmp6(std::span(m, n), ns->target, all_nodes6, 255);
    return;
  }
  // RFC 4861 7.2.3: the source's link-layer address goes into the cache, as stale when it
  // is new or different.
  if (ns->opts.source_link_layer) {
    v6::neighbor* e = v6_neighbor(h.source);
    if (!e) {
      e = &v6_new_neighbor(h.source, now);
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
    } else if (e->state == v6::nud::incomplete) {
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      v6_flush_pending(h.source, &e->mac);
    } else if (e->mac != *ns->opts.source_link_layer) {
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
    }
  }
  std::byte m[32]{};
  const std::size_t n = nd::write_na(m, ns->target, true, true, cfg_.mac);
  ++v.s->st.neighbor_advertisements_sent;
  // To the solicitation's source (7.2.4): through the neighbor cache when the source is on
  // the link as we know it, else straight to the link-layer address it gave (it came over
  // the link, though from outside our on-link prefixes).
  const bool off_link = v6_next_hop(h.source).is_any();
  (void)send_icmp6(std::span(m, n), ns->target, h.source, 255, false,
                   off_link && ns->opts.source_link_layer ? &*ns->opts.source_link_layer : nullptr);
}

void stack::on_na(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto na = nd::parse_na(h, msg);
  if (!na) {
    ++v.s->st.nd_invalid;
    return;
  }
  if (v6::address_slot* mine = v6_find_address(na->target)) {
    // RFC 4862 5.4.4: an advertisement for a tentative address means it is a duplicate;
    // for one in use, another node claims it (logged: counted).
    if (mine->state == v6::address_state::tentative) {
      v6_dad_failed(*mine);
    } else if (mine->usable()) {
      ++v.s->st.address_conflicts;
    }
    return;
  }
  v6::neighbor* e = v6_neighbor(na->target);
  if (!e)
    return; // RFC 4861 7.2.5: no entry, no new one
  const time::instant now = clock_.now();
  const auto& lla = na->opts.target_link_layer;
  if (e->state == v6::nud::incomplete) {
    if (!lla)
      return;
    e->mac = *lla;
    e->state = na->solicited ? v6::nud::reachable : v6::nud::stale;
    e->timer = na->solicited ? after_ms(now, v.s->reachable_ms) : time::instant::max();
    e->probes = 0;
    e->router = na->router;
    note_deadline(e->timer);
    v6_flush_pending(e->ip, &e->mac);
    return;
  }
  const bool different = lla && *lla != e->mac;
  if (!na->override_flag && different) {
    if (e->state == v6::nud::reachable) {
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
    }
    return;
  }
  if (lla)
    e->mac = *lla;
  if (na->solicited) {
    e->state = v6::nud::reachable;
    e->timer = after_ms(now, v.s->reachable_ms);
    e->probes = 0;
    note_deadline(e->timer);
  } else if (different) {
    e->state = v6::nud::stale;
    e->timer = time::instant::max();
  }
  if (e->router && !na->router) // no longer a router (7.2.5): out of the router list
    v6_next_hop_gone(e->ip, true);
  e->router = na->router;
}

void stack::on_ra(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto ra = nd::parse_ra(h, msg);
  if (!ra) {
    ++v.s->st.nd_invalid;
    return;
  }
  ++v.s->st.router_advertisements;
  const time::instant now = clock_.now();
  auto& s = *v.s;
  // RFC 4861 6.3.7: once a solicitation went and an advertisement came, no more. One not
  // yet sent still goes, alone.
  if (s.rs_left == v6::max_rtr_solicitations && s.rs_at != time::instant::max()) {
    s.rs_left = 1;
  } else if (s.rs_left < v6::max_rtr_solicitations) {
    s.rs_at = time::instant::max();
    s.rs_left = 0;
  }
  const bool flags_changed = !s.ra_seen || s.ra_managed != ra->managed || s.ra_other != ra->other;
  s.ra_seen = true;
  s.ra_managed = ra->managed;
  s.ra_other = ra->other;
  if (flags_changed && s.flags_hook)
    s.flags_hook(s.flags_ctx);
  if (ra->hop_limit != 0)
    s.hop_limit = ra->hop_limit;
  if (ra->reachable_time != 0 && ra->reachable_time != s.base_reachable_ms &&
      ra->reachable_time <= 3600000) {
    s.base_reachable_ms = ra->reachable_time;
    v6_randomize_reachable();
  }
  if (ra->retrans_timer != 0)
    s.retrans_ms = ra->retrans_timer;
  if (ra->opts.mtu && *ra->opts.mtu >= ip::v6::minimum_mtu && *ra->opts.mtu <= caps_.mtu &&
      *ra->opts.mtu != s.link_mtu) {
    s.link_mtu = static_cast<std::uint16_t>(*ra->opts.mtu);
    v6_apply_path_mtu(nullptr); // the connections' segments follow the link
  }
  // The default router list (6.3.4).
  v6::router* r = nullptr;
  for (auto& e : v.routers)
    if (!e.ip.is_any() && e.ip == h.source)
      r = &e;
  if (ra->router_lifetime == 0) {
    if (r)
      v6_next_hop_gone(h.source, true);
  } else {
    if (!r)
      for (auto& e : v.routers)
        if (e.ip.is_any()) {
          r = &e;
          break;
        }
    if (r) {
      r->ip = h.source;
      r->until = now + time::seconds(ra->router_lifetime);
      note_deadline(r->until);
    }
  }
  // The router's link-layer address (6.3.4: stale when new or changed).
  if (ra->opts.source_link_layer) {
    v6::neighbor* e = v6_neighbor(h.source);
    if (!e) {
      e = &v6_new_neighbor(h.source, now);
      e->mac = *ra->opts.source_link_layer;
      e->state = v6::nud::stale;
    } else if (e->state == v6::nud::incomplete || e->mac != *ra->opts.source_link_layer) {
      const bool was_incomplete = e->state == v6::nud::incomplete;
      e->mac = *ra->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      if (was_incomplete)
        v6_flush_pending(h.source, &e->mac);
    }
    e->router = true;
  } else if (v6::neighbor* e = v6_neighbor(h.source)) {
    e->router = true;
  }
  // Prefixes: on-link ones (6.3.4) and autonomous ones (RFC 4862 5.5.3), every one the
  // advertisement carries.
  nd::for_each_prefix(msg.subspan(16), [&](const nd::prefix_info& pi) {
    v6_on_prefix(pi, now, h.destination.is_multicast());
  });
}

void stack::v6_on_prefix(const nd::prefix_info& pi, time::instant now, bool multicast_ra) noexcept {
  auto v = v6v();
  auto& s = *v.s;
  if (pi.prefix.is_link_local() || pi.prefix.is_multicast() || pi.length > 128 ||
      pi.preferred_lifetime > pi.valid_lifetime) {
    ++s.st.prefixes_ignored;
    return;
  }
  if (pi.on_link) {
    v6::prefix* p = nullptr;
    for (auto& e : v.prefixes)
      if (e.length == pi.length && e.prefix.matches(pi.prefix, pi.length))
        p = &e;
    if (pi.valid_lifetime == 0) {
      if (p)
        *p = {};
    } else {
      if (!p)
        for (auto& e : v.prefixes)
          if (e.length == 0) {
            p = &e;
            break;
          }
      if (p) {
        p->prefix = pi.prefix;
        p->length = pi.length;
        p->until = lifetime(now, pi.valid_lifetime);
        note_deadline(p->until);
      } else {
        ++s.st.prefixes_ignored;
      }
    }
  }
  if (!pi.autonomous)
    return;
  if (pi.length != 64) { // an identifier is 64 bits on Ethernet (RFC 4862 5.5.3 (d))
    ++s.st.prefixes_ignored;
    return;
  }
  v6::address_slot* existing = nullptr;
  for (auto& a : v.addresses)
    if (a.state != v6::address_state::unused && a.autoconfigured &&
        a.address.matches(pi.prefix, 64))
      existing = &a;
  if (!existing) {
    if (pi.valid_lifetime == 0)
      return;
    // From a multicast advertisement, the detection waits a random delay (5.4.2).
    io::ipv6_address prefix = pi.prefix;
    for (int i = 8; i < 16; ++i)
      prefix.bytes[i] = 0;
    if (!v6_add_stable(prefix, 0, true, lifetime(now, pi.preferred_lifetime),
                       lifetime(now, pi.valid_lifetime), multicast_ra))
      ++s.st.prefixes_ignored;
    return;
  }
  // A duplicate (its identifiers spent, RFC 7217 6) keeps the lifetimes it had: it goes
  // when its valid lifetime ends, and a later advertisement tries the prefix again.
  if (existing->state == v6::address_state::duplicate)
    return;
  // 5.5.3 (e): the preferred lifetime as given; the valid lifetime as given if above
  // two hours or above what remains, else two hours (no shortening by a stray RA).
  existing->preferred_until = lifetime(now, pi.preferred_lifetime);
  if (existing->state == v6::address_state::deprecated && pi.preferred_lifetime != 0)
    existing->state = v6::address_state::preferred;
  const time::instant given = lifetime(now, pi.valid_lifetime);
  if (given > now + v6::two_hours || given > existing->valid_until)
    existing->valid_until = given;
  else if (existing->valid_until > now + v6::two_hours)
    existing->valid_until = now + v6::two_hours;
  note_deadline(std::min(existing->preferred_until, existing->valid_until));
}

void stack::on_redirect(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto r = nd::parse_redirect(h, msg);
  // 8.1: from the current first hop for the destination.
  if (!r || v6_next_hop(r->destination) != h.source) {
    ++v.s->st.nd_invalid;
    return;
  }
  ++v.s->st.redirects;
  auto& d = v6_destination(r->destination);
  d.redirect = r->target;
  d.redirected_by = h.source;
  // 8.3: the target's link-layer address, if given, into the cache.
  if (r->opts.target_link_layer) {
    const time::instant now = clock_.now();
    v6::neighbor* e = v6_neighbor(r->target);
    if (!e)
      e = &v6_new_neighbor(r->target, now);
    if (e->state == v6::nud::incomplete || e->state == v6::nud::unused ||
        e->mac != *r->opts.target_link_layer) {
      const bool was_incomplete = e->state == v6::nud::incomplete;
      e->mac = *r->opts.target_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      if (was_incomplete)
        v6_flush_pending(r->target, &e->mac);
    }
    if (r->target != r->destination)
      e->router = true;
  }
}

// --- output -----------------------------------------------------------------------------------
vtr::lease stack::begin_ipv6(std::size_t payload) noexcept {
  if (ethernet::header_size + ip::v6::header_size + payload > max_frame)
    return {};
  vtr::lease f = new_frame();
  if (f.empty())
    return f;
  f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::v6::header_size));
  return f;
}

void stack::finish_ipv6(vtr::lease& f, std::uint8_t next_header, const io::ipv6_address& src,
                        const io::ipv6_address& dst, std::uint8_t hop_limit,
                        std::uint8_t traffic_class, std::uint32_t flow_label) noexcept {
  ip::v6::header h;
  h.traffic_class = traffic_class;
  h.flow_label = flow_label;
  h.payload_length = static_cast<std::uint16_t>(f.size());
  h.next_header = next_header;
  h.hop_limit = hop_limit;
  h.source = src;
  h.destination = dst;
  ip::v6::write(f.prepend(ip::v6::header_size), h);
}

std::uint32_t stack::flow_label6(const io::ipv6_address& src, const io::ipv6_address& dst,
                                 std::uint8_t protocol, std::uint16_t sport,
                                 std::uint16_t dport) noexcept {
  // RFC 6437 appendix A: a hash of the 5-tuple under a secret key, so labels are uniform
  // over the 20 bits and an observer cannot predict another flow's (RFC 6437 6.1). Its
  // first nonzero 20 bits of the 64; 1 should all three be zero.
  std::byte m[37];
  std::memcpy(m, src.bytes.data(), 16);
  std::memcpy(m + 16, dst.bytes.data(), 16);
  m[32] = std::byte{protocol};
  store_be16(m + 33, sport);
  store_be16(m + 35, dport);
  std::uint64_t h = random::siphash24(v6v().s->flow_key, m);
  for (int i = 0; i < 3; ++i, h >>= 20)
    if (const auto label = static_cast<std::uint32_t>(h & 0xfffff); label != 0)
      return label;
  return 1;
}

bool stack::send_icmp6(std::span<const std::byte> msg, const io::ipv6_address& src,
                       const io::ipv6_address& dst, std::uint8_t hop_limit, bool router_alert,
                       const io::mac_address* direct) noexcept {
  const std::size_t extra = router_alert ? ip::v6::router_alert_header_size : 0;
  vtr::lease f = begin_ipv6(extra + msg.size());
  if (f.empty())
    return true;
  if (router_alert)
    ip::v6::write_router_alert_header(f.append(static_cast<std::uint32_t>(extra)),
                                      ip::v6::next::icmp6);
  auto out = f.append(static_cast<std::uint32_t>(msg.size()));
  std::memcpy(out.data(), msg.data(), msg.size());
  out[2] = out[3] = std::byte{0};
  icmp6::seal(src, dst, out);
  finish_ipv6(f, router_alert ? ip::v6::next::hop_by_hop : ip::v6::next::icmp6, src, dst,
              hop_limit);
  return send_ipv6(std::move(f), dst, direct);
}

namespace {
// The ICMPv6 type of a packet's upper layer, found past any extension headers (a first
// fragment's included) without validating them; -1 when it is not ICMPv6, or cannot be
// told (a later fragment, a header that runs past the packet). RFC 4443 2.4 (e.1, e.2).
int quoted_icmp6_type(const ip::v6::parsed& pk) noexcept {
  std::uint8_t next = pk.h.next_header;
  std::size_t at = 0;
  const auto p = pk.payload;
  for (int hops = 0; hops < 16; ++hops) {
    switch (next) {
    case ip::v6::next::icmp6:
      return at < p.size() ? std::to_integer<int>(p[at]) : -1;
    case ip::v6::next::hop_by_hop:
    case ip::v6::next::routing:
    case ip::v6::next::destination:
      if (at + 2 > p.size())
        return -1;
      next = std::to_integer<std::uint8_t>(p[at]);
      at += (std::to_integer<std::size_t>(p[at + 1]) + 1) * 8;
      break;
    case ip::v6::next::fragment:
      if (at + 8 > p.size() || (load_be16(p.data() + at + 2) & 0xfff8) != 0)
        return -1; // a later fragment: its upper header is not in it
      next = std::to_integer<std::uint8_t>(p[at]);
      at += 8;
      break;
    default:
      return -1;
    }
  }
  return -1;
}
} // namespace

void stack::send_icmp6_error(std::uint8_t type, std::uint8_t code, std::uint32_t pointer,
                             const ip::v6::parsed& pk, bool even_multicast) noexcept {
  auto v = v6v();
  // RFC 4443 2.4 (e): not in answer to an error or a redirect, nor to a packet whose source
  // does not name one node, nor (but for the exceptions) to a multicast destination.
  if (pk.h.source.is_any() || pk.h.source.is_multicast() ||
      (pk.h.destination.is_multicast() && !even_multicast))
    return;
  if (const int t = quoted_icmp6_type(pk);
      t >= 0 && (icmp6::is_error(static_cast<std::uint8_t>(t)) || t == icmp6::type::redirect))
    return;
  // (f): rate limited, with the IPv4 errors' bucket.
  if (!icmp_token(clock_.now())) {
    ++v.s->st.errors_rate_limited;
    return;
  }
  const io::ipv6_address src =
      pk.h.destination.is_multicast() ? ipv6_source_for(pk.h.source) : pk.h.destination;
  if (src.is_any())
    return;
  // The offending packet from its IPv6 header, which sits just before the payload.
  const std::span<const std::byte> packet(pk.payload.data() - ip::v6::header_size,
                                          ip::v6::header_size + pk.payload.size());
  const std::size_t quote = std::min(packet.size(), icmp6::max_error_size);
  vtr::lease f = begin_ipv6(icmp6::header_size + quote);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(icmp6::header_size + quote));
  (void)icmp6::write_error(out, type, code, pointer, packet);
  icmp6::seal(src, pk.h.source, out);
  finish_ipv6(f, ip::v6::next::icmp6, src, pk.h.source, v.s->hop_limit);
  ++v.s->st.errors_sent;
  (void)send_ipv6(std::move(f), pk.h.source);
}

bool stack::ipv6_on_link(const io::ipv6_address& a) noexcept {
  return has_ipv6() && !a.is_multicast() && !a.is_any() && v6_next_hop(a) == a;
}

io::ipv6_address stack::v6_next_hop(const io::ipv6_address& dst) noexcept {
  auto v = v6v();
  if (dst.is_link_local() || dst.is_multicast())
    return dst;
  for (const auto& d : v.destinations)
    if (!d.redirect.is_any() && d.dst == dst)
      return d.redirect;
  for (const auto& a : v.addresses) // our own prefixes are on the link (static addresses)
    if (a.usable() && !a.autoconfigured && !a.address.is_link_local() &&
        a.address.matches(dst, a.prefix_length))
      return dst;
  for (const auto& p : v.prefixes)
    if (p.length != 0 && dst.matches(p.prefix, p.length))
      return dst;
  // A default router: one known reachable first (RFC 4861 6.3.6); else round robin, from
  // the one after the last whose resolution failed (v6_router_failed).
  const v6::router* pick = nullptr;
  const std::size_t count = v.routers.size();
  for (std::size_t k = 0; k < count; ++k) {
    const v6::router& r = v.routers[(v.s->router_next + k) % count];
    if (r.ip.is_any())
      continue;
    const v6::neighbor* n = v6_neighbor(r.ip);
    if (n && n->state != v6::nud::incomplete) {
      pick = &r;
      break;
    }
    if (!pick)
      pick = &r;
  }
  return pick ? pick->ip : io::ipv6_address{}; // none: not on-link (RFC 4943)
}

void stack::v6_reachability_hint(const io::ipv6_address& dst, bool reachable,
                                 time::instant now) noexcept {
  v6::neighbor* e = v6_neighbor(v6_next_hop(dst));
  if (!e || e->state == v6::nud::incomplete)
    return;
  if (reachable) { // RFC 4861 7.3.1: an upper layer's confirmation (TCP forward progress)
    e->state = v6::nud::reachable;
    e->timer = after_ms(now, v6v().s->reachable_ms);
    e->probes = 0;
  } else if (e->state != v6::nud::probe) {
    // The upper layer suspects the path (RFC 9293 MUST-20): the hop is probed now, as
    // DELAY's end would (7.3.3), and removed if it does not answer.
    e->state = v6::nud::delay;
    e->timer = now;
  }
  note_deadline(e->timer);
}

void stack::v6_next_hop_gone(const io::ipv6_address& ip, bool router) noexcept {
  auto v = v6v();
  // RFC 4861 6.3.5: a router leaving the Default Router List takes the destinations sent
  // through it along: those redirected to it choose their next hop again (7.3.3 likewise
  // for a next hop found unreachable, `router` false: it stays in the list, 6.3.6). The
  // redirects it gave go too: they were its advice for destinations routed through it, and
  // nothing else would end them (decided by Claude under the delegation; 8.3 keeps them
  // no longer than the first hop that sent them).
  if (router)
    for (auto& r : v.routers)
      if (!r.ip.is_any() && r.ip == ip)
        r = {};
  for (auto& d : v.destinations)
    if (!d.redirect.is_any() && (d.redirect == ip || (router && d.redirected_by == ip))) {
      d.redirect = {};
      d.redirected_by = {};
    }
}

void stack::v6_router_failed(const io::ipv6_address& ip) noexcept {
  auto v = v6v();
  for (std::size_t i = 0; i < v.routers.size(); ++i)
    if (!v.routers[i].ip.is_any() && v.routers[i].ip == ip)
      v.s->router_next = static_cast<std::uint8_t>((i + 1) % v.routers.size());
}

bool stack::send_ipv6_fragments(std::uint8_t next_header, const io::ipv6_address& src,
                                const io::ipv6_address& dst, std::uint8_t hop_limit,
                                std::span<const std::byte> head, std::span<const std::byte> body,
                                std::uint16_t mtu, std::uint32_t flow_label) noexcept {
  auto v = v6v();
  const std::size_t total = head.size() + body.size();
  // Each fragment's data a multiple of 8 bytes but the last's.
  const std::size_t per =
      (std::size_t{mtu} - ip::v6::header_size - ip::v6::fragment_header_size) & ~std::size_t{7};
  // To a next hop not yet resolved, each fragment waits in the queue as a packet of its own
  // (RFC 4861 7.2.2), where a newer one would push out an older: the datagram goes only if
  // every fragment finds a free place (a part of it could never be reassembled). Else
  // none goes and the caller hears so; resolution starts, for the next try.
  if (!dst.is_multicast()) {
    const io::ipv6_address hop = v6_next_hop(dst);
    const v6::neighbor* e = hop.is_any() ? nullptr : v6_neighbor(hop);
    if (!hop.is_any() && (!e || e->state == v6::nud::incomplete)) {
      std::size_t free = 0;
      for (const auto& p : v.pending)
        free += p.frame.empty() ? 1 : 0;
      if ((total + per - 1) / per > free) {
        ++v.s->st.fragments_unqueued;
        if (!e) {
          v6_start_resolution(hop, clock_.now());
          send_ns(hop, io::ipv6_address::solicited_node(hop), false);
        }
        return false;
      }
    }
  }
  std::byte m[20];
  std::memcpy(m, dst.bytes.data(), 16);
  store_be32(m + 16, v.s->frag_id++);
  const auto id = static_cast<std::uint32_t>(random::siphash24(v.s->frag_key, m));
  ++v.s->st.datagrams_fragmented;
  for (std::size_t off = 0; off < total;) {
    const std::size_t n = std::min(per, total - off);
    vtr::lease f = begin_ipv6(ip::v6::fragment_header_size + n);
    if (f.empty()) {
      ++v.s->st.fragmentation_failures;
      return false;
    }
    auto out = f.append(static_cast<std::uint32_t>(ip::v6::fragment_header_size + n));
    ip::v6::write_fragment_header(out, next_header, static_cast<std::uint16_t>(off / 8),
                                  off + n < total, id);
    auto data = out.subspan(ip::v6::fragment_header_size);
    for (std::size_t i = 0; i < n;) { // [off, off + n) of head then body
      const std::size_t at = off + i;
      const auto from = at < head.size() ? head.subspan(at) : body.subspan(at - head.size());
      const std::size_t k = std::min(from.size(), n - i);
      std::memcpy(data.data() + i, from.data(), k);
      i += k;
    }
    finish_ipv6(f, ip::v6::next::fragment, src, dst, hop_limit, 0, flow_label);
    ++v.s->st.fragments_sent;
    if (!send_ipv6(std::move(f), dst)) {
      ++v.s->st.fragmentation_failures;
      return false;
    }
    off += n;
  }
  return true;
}

void stack::v6_start_resolution(const io::ipv6_address& hop, time::instant now) noexcept {
  v6::neighbor& e = v6_new_neighbor(hop, now);
  e.state = v6::nud::incomplete;
  e.probes = 1; // the caller sends the first solicitation
  e.timer = after_ms(now, v6v().s->retrans_ms);
  note_deadline(e.timer);
}

bool stack::send_ipv6(vtr::lease f, const io::ipv6_address& dst, const io::mac_address* direct,
                      std::uint32_t segment_size) noexcept {
  auto v = v6v();
  auto eth = f.prepend(ethernet::header_size);
  ethernet::header h{{}, cfg_.mac, ethernet::type_ipv6};
  ++v.s->st.sent;
  if (dst.is_multicast() || direct) {
    h.destination = direct ? *direct : io::mac_address::for_ipv6_multicast(dst);
    ethernet::write(eth, h);
    return send_frame(std::move(f));
  }
  const io::ipv6_address hop = v6_next_hop(dst);
  if (hop.is_any()) {
    ++v.s->st.no_route;
    return true;
  }
  const time::instant now = clock_.now();
  v6::neighbor* e = v6_neighbor(hop);
  if (e && e->state != v6::nud::incomplete) {
    e->used = now;
    if (e->state == v6::nud::stale) { // 7.3.3: first use of a stale entry starts the delay
      e->state = v6::nud::delay;
      e->timer = now + v6::delay_first_probe;
      note_deadline(e->timer);
    }
    h.destination = e->mac;
    ethernet::write(eth, h);
    return send_frame(std::move(f), segment_size);
  }
  if (segment_size != 0) // too large to wait in the queue: the sender takes it back
    return false;
  // Resolve: park the frame and solicit (7.2.2).
  // The entry first: making it may evict a resolving neighbor, freeing its frames. The
  // queue has a place per entry, so the frame always finds one.
  ethernet::write(eth, h);
  const bool solicit = !e;
  if (!e)
    v6_start_resolution(hop, now);
  if (v6::pending_frame* slot = v6_pending_slot(hop)) {
    slot->frame = std::move(f);
    slot->next_hop = hop;
    slot->seq = v.s->pending_seq++;
  } else {
    ++v.s->st.pending_dropped;
  }
  if (solicit) // after queueing: the solicitation takes the frame's source (v6_solicit_source)
    send_ns(hop, io::ipv6_address::solicited_node(hop), false);
  return true;
}

// --- timers -----------------------------------------------------------------------------------
time::instant stack::v6_deadline() noexcept {
  auto v = v6v();
  time::instant t = std::min({v.s->rs_at, v.s->general_report_at, v.s->reachable_until});
  for (const auto& a : v.addresses) {
    if (a.state == v6::address_state::unused)
      continue;
    // Only what is still ahead: a tentative address looks at its preferred lifetime when DAD
    // ends, a deprecated one has it behind it, a duplicate waits for its valid lifetime only.
    t = std::min(t, a.valid_until);
    if (a.state == v6::address_state::tentative)
      t = std::min(t, a.dad_at);
    else if (a.state == v6::address_state::preferred)
      t = std::min(t, a.preferred_until);
  }
  for (const auto& n : v.neighbors)
    if (n.state != v6::nud::unused)
      t = std::min(t, n.timer);
  for (const auto& r : v.routers)
    if (!r.ip.is_any())
      t = std::min(t, r.until);
  for (const auto& p : v.prefixes)
    if (p.length != 0)
      t = std::min(t, p.until);
  for (const auto& g : v.groups) {
    if (g.reports_left != 0)
      t = std::min(t, g.report_at);
    t = std::min(t, g.query_at);
  }
  if (v.s->v1_mode)
    t = std::min(t, v.s->v1_querier_until);
  for (const auto& d : v.destinations)
    if (d.mtu != 0)
      t = std::min(t, d.mtu_until);
  for (const auto& r : v.reasm)
    if (r.in_use())
      t = std::min(t, r.deadline);
  return t;
}

void stack::v6_service(time::instant now) noexcept {
  auto v = v6v();
  auto& s = *v.s;
  if (s.v1_mode && now >= s.v1_querier_until)
    v6_mld_mode(false); // no MLDv1 querier heard for the timeout: MLDv2 again (8.2.1)
  // Reports due first: a solicited-node group's join goes before its address's first
  // solicitation (RFC 4862 5.4.2). Changes made below are reported at the end.
  v6_send_reports(now);
  // Addresses: DAD steps, then lifetimes. A duplicate is removed at the end of its valid
  // lifetime too, freeing its slot (a later advertisement of its prefix forms it again).
  for (auto& a : v.addresses) {
    if (a.state == v6::address_state::unused)
      continue;
    if (a.state == v6::address_state::tentative && now >= a.dad_at) {
      if (a.dad_left > 0) {
        --a.dad_left;
        send_ns(a.address, io::ipv6_address::solicited_node(a.address), true);
        a.dad_at = after_ms(now, s.retrans_ms);
      } else { // no reply within RetransTimer: the address is ours (RFC 4862 5.4)
        a.state =
            now >= a.preferred_until ? v6::address_state::deprecated : v6::address_state::preferred;
        a.dad_at = time::instant::max();
        if (a.address.is_link_local() && !s.rs_left && s.rs_at == time::instant::max()) {
          // RFC 4861 6.3.7: solicit routers once the link-local address is usable, after a
          // random delay of up to MAX_RTR_SOLICITATION_DELAY; at least once, even when an
          // advertisement came first (then only once).
          s.rs_left = s.ra_seen ? 1 : v6::max_rtr_solicitations;
          s.rs_at = now + time::milliseconds(static_cast<std::int64_t>(rng_.below(1000)));
        }
        if (a.address.is_link_local()) {
          // RFC 3810 5.2.13: the reports sent so far came from the unspecified address,
          // which routers discard; every group joined is reported again from this one.
          for (auto& g : v.groups)
            if (g.refs != 0 && !g.leaving && reportable(g.group)) {
              g.reports_left = v6::mld_robustness;
              g.report_at = now;
            }
        }
      }
    }
    if (now >= a.valid_until) {
      v6_remove_address(a);
      continue;
    }
    if (a.state == v6::address_state::preferred && now >= a.preferred_until)
      a.state = v6::address_state::deprecated;
  }
  if (hooks_->v6_reasm_expire)
    hooks_->v6_reasm_expire(*this, now);
  // Path MTU estimates age out: the link MTU is tried again (RFC 8201 4).
  for (auto& d : v.destinations) {
    if (d.mtu == 0 || now < d.mtu_until)
      continue;
    d.mtu = 0;
    d.mtu_until = time::instant::max();
    ++s.st.path_mtu_expired;
    const io::ipv6_address dst = d.dst;
    v6_apply_path_mtu(&dst);
  }
  if (now >= s.reachable_until)
    v6_randomize_reachable(); // every two hours (6.3.2)
  if (now >= s.rs_at) {
    if (s.rs_left > 0) {
      --s.rs_left;
      send_rs();
      s.rs_at = s.rs_left > 0 ? now + v6::rtr_solicitation_interval : time::instant::max();
    } else {
      s.rs_at = time::instant::max();
    }
  }
  // Neighbors (RFC 4861 7.3.3).
  for (auto& n : v.neighbors) {
    if (n.state == v6::nud::unused || now < n.timer)
      continue;
    switch (n.state) {
    case v6::nud::incomplete:
      if (n.probes < v6::max_multicast_solicit) {
        ++n.probes;
        n.timer = after_ms(now, s.retrans_ms);
        send_ns(n.ip, io::ipv6_address::solicited_node(n.ip), false);
      } else { // resolution failed: what waited draws address unreachable (7.2.2)
        ++s.st.resolution_failures;
        v6_router_failed(n.ip);
        v6_next_hop_gone(n.ip, false);
        v6_flush_pending(n.ip, nullptr);
        n = {};
      }
      break;
    case v6::nud::reachable:
      n.state = v6::nud::stale;
      n.timer = time::instant::max();
      break;
    case v6::nud::delay:
      n.state = v6::nud::probe;
      n.probes = 1;
      n.timer = after_ms(now, s.retrans_ms);
      send_ns(n.ip, n.ip, false);
      break;
    case v6::nud::probe:
      if (n.probes < v6::max_unicast_solicit) {
        ++n.probes;
        n.timer = after_ms(now, s.retrans_ms);
        send_ns(n.ip, n.ip, false);
      } else {
        ++s.st.resolution_failures;
        v6_router_failed(n.ip);
        v6_next_hop_gone(n.ip, false);
        n = {};
      }
      break;
    default:
      n.timer = time::instant::max();
      break;
    }
  }
  for (auto& r : v.routers)
    if (!r.ip.is_any() && now >= r.until) {
      const io::ipv6_address ip = r.ip;
      v6_next_hop_gone(ip, true);
    }
  for (auto& p : v.prefixes)
    if (p.length != 0 && now >= p.until)
      p = {};
  v6_send_reports(now);
}

} // namespace vtr::net
