// The stack's IPv6 side (decision 0043): the public IPv6 interface, addresses with RFC 7217
// interface identifiers and their duplicate address detection's outcome (RFC 4862), input
// and acceptance, ICMPv6 input with echo (RFC 4443), path MTU (RFC 8201) and the timers.
// Neighbor discovery is in stack_nd6.cpp, MLD in stack_mld6.cpp, the output path in
// stack_output6.cpp. Reached only through the IPv6 hooks, so a stack without IPv6 links
// none of it.
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;

namespace {
constexpr std::uint64_t purpose_frag = 0x66726167; // "frag"
constexpr std::uint64_t purpose_flow = 0x666c6f77; // "flow"
constexpr io::ipv6_address link_local_prefix =
    io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0);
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

bool stack::set_ipv6_events(const ipv6_events* events, void* ctx) noexcept {
  if (!hooks_->v6_tables)
    return false;
  auto& s = *v6v().s;
  if (events != nullptr && s.events != nullptr)
    return false;
  s.events = events;
  s.events_ctx = ctx;
  return true;
}

void stack::v6_addresses_changed() noexcept {
  const auto& s = *v6v().s;
  if (s.events != nullptr)
    s.events->addresses_changed(s.events_ctx);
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
  // The identifiers' key is ipv6_config::stable_secret (protocol_stack), kept across restarts.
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
  if (!a.stable || a.dad_counter >= v6::idgen_retries) {
    v6_addresses_changed();
    return;
  }
  const v6::address_slot old = a;
  a = {};
  io::ipv6_address prefix = old.address;
  for (int i = 8; i < 16; ++i)
    prefix.bytes[i] = 0;
  if (!v6_add_stable(prefix, static_cast<std::uint8_t>(old.dad_counter + 1), old.autoconfigured,
                     old.preferred_until, old.valid_until, true)) {
    a = old;
    v6_addresses_changed();
  }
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
  v6_addresses_changed();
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
  } else if (e.protocol == ip::v6::next::icmp6 && !too_big && echo_waiters_ &&
             std::to_integer<std::uint8_t>(e.transport[0]) == icmp6::type::echo_request) {
    // About a ping of ours: it ends with the error, as tcp6's hook names it.
    const bool no_route =
        e.type == icmp6::type::dest_unreachable && e.code == icmp6::unreachable::no_route;
    if (echo_input(e.original_destination, e.transport,
                   no_route ? io::error::network_unreachable : io::error::host_unreachable))
      return;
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
        v6_addresses_changed();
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
