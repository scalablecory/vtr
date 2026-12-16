// The stack's IPv4 multicast membership: the host side of IGMPv3 (RFC 3376) with its IGMPv1
// and IGMPv2 compatibility modes (RFC 3376 7.2.1, speaking RFC 1112 and RFC 2236 to older
// queriers): the group table, State-Change Reports, answers to queries and the Host
// Compatibility Mode. It mirrors stack_mld6.cpp (MLDv2, RFC 3810): change both. Reached
// only through the entry points join_group installs (igmp::state), so a program that joins
// no IPv4 group links none of it.
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace wire = ip::igmp;

namespace {
// No IGMP message is ever sent about the all-systems group (RFC 3376 5).
bool reportable(io::ipv4_address g) noexcept { return g != wire::all_systems; }

// Groups gathered for one kind of record, reported in batches of up to 32 records.
struct record_batch {
  io::ipv4_address groups[32];
  std::size_t count = 0;
};
} // namespace

void stack::hook_igmp_input(stack& s, const ip::parsed& pk) noexcept { s.on_igmp(pk); }
void stack::hook_igmp_service(stack& s, time::instant now) noexcept { s.igmp_service(now); }

// A new interface address: every group is reported again from it, as after a join.
void stack::hook_igmp_readdress(stack& s) noexcept {
  const time::instant now = s.clock_.now();
  for (auto& e : s.groups_)
    if (e.listening() && reportable(e.address)) {
      e.reports_left = s.igmp_->robustness;
      e.report_at = now;
    }
  s.igmp_note_due();
}

// --- joins and leaves (RFC 3376 5.1) ---------------------------------------------------------

bool stack::join_group(io::ipv4_address g) noexcept {
  if (!g.is_multicast() || !igmp_)
    return false;
  auto& s = *igmp_;
  if (!s.input) {
    s.input = &hook_igmp_input;
    s.service = &hook_igmp_service;
    s.readdress = &hook_igmp_readdress;
  }
  for (auto& e : groups_)
    if (e.listening() && e.address == g)
      return true;
  // A group still reporting its leave takes the join in the same entry: the new change is
  // reported at once and its count starts again (5.1).
  igmp::group* slot = nullptr;
  for (auto& e : groups_)
    if (e.leaving && e.address == g)
      slot = &e;
  for (auto& e : groups_)
    if (!slot && !e.in_use())
      slot = &e;
  if (!slot)
    return false;
  *slot = {};
  slot->address = g;
  if (reportable(g)) { // a State-Change Report now, Robustness Variable times in all
    slot->reports_left = s.robustness;
    slot->report_at = clock_.now();
  }
  igmp_note_due();
  return true;
}

void stack::leave_group(io::ipv4_address g) noexcept {
  if (!igmp_)
    return;
  auto& s = *igmp_;
  for (auto& e : groups_) {
    if (!e.listening() || e.address != g)
      continue;
    if (e.query_sources) // no reception state, no answer to a query (5.2)
      s.query_source_count = 0;
    if (reportable(g) && s.compat == igmp::mode::v3) {
      // Keep the entry for its State-Change Reports (it no longer accepts the group); a
      // pending join report gives way to them, the count starting again (5.1).
      e.leaving = true;
      e.query_at = time::instant::max();
      e.query_sources = false;
      e.reports_left = s.robustness;
      e.report_at = clock_.now();
    } else {
      // IGMPv2 (RFC 2236 3): a Leave Group to all-routers if ours was the last report;
      // IGMPv1 has none (RFC 2236 6).
      if (reportable(g) && s.compat == igmp::mode::v2 && e.last_reporter) {
        std::byte m[wire::size];
        wire::write(m, wire::leave, g);
        ++stats_.igmp_leaves;
        igmp_send(m, wire::all_routers);
      }
      e = {};
    }
    break;
  }
  igmp_note_due();
}

// --- output -------------------------------------------------------------------------------

void stack::igmp_send(std::span<const std::byte> msg, io::ipv4_address dst) noexcept {
  // TTL 1, the Router Alert option and Internetwork Control (RFC 3376 4, RFC 2236 2). The
  // source is the interface address, 0.0.0.0 before there is one (RFC 3376 4.2.13).
  constexpr std::uint32_t hl = ip::header_size + ip::router_alert_size;
  vtr::lease f = new_frame();
  if (f.empty())
    return;
  f.clear(static_cast<std::uint32_t>(ethernet::header_size + hl));
  auto body = f.append(static_cast<std::uint32_t>(msg.size()));
  std::copy(msg.begin(), msg.end(), body.begin());
  ip::header h;
  h.header_length = hl;
  h.tos = wire::tos;
  h.total_length = static_cast<std::uint16_t>(hl + msg.size());
  h.id = ip_id_++;
  h.ttl = 1;
  h.protocol = ip::proto::igmp;
  h.source = cfg_.ip.address;
  h.destination = dst;
  auto hdr = f.prepend(hl);
  ip::write_router_alert(hdr.subspan(ip::header_size));
  ip::write(hdr, h);
  send_ipv4(std::move(f), dst);
}

void stack::igmp_report(std::span<const io::ipv4_address> groups,
                        std::uint8_t record_type) noexcept {
  // Records that do not fit one report go in as many as needed (RFC 3376 4.2.16).
  constexpr std::size_t per = 32;
  for (std::size_t i = 0; i < groups.size(); i += per) {
    const std::size_t n = std::min(per, groups.size() - i);
    std::byte m[8 + per * wire::record_size];
    std::size_t len = wire::write_report_header(m, static_cast<std::uint16_t>(n));
    for (std::size_t k = 0; k < n; ++k)
      len += wire::write_record(m + len, record_type, groups[i + k]);
    wire::finish_report(std::span(m, len));
    ++stats_.igmp_reports;
    if (record_type == wire::change_to_include)
      ++stats_.igmp_leaves;
    igmp_send(std::span(m, len), wire::all_v3_routers);
  }
}

void stack::igmp_report_sources(io::ipv4_address group) noexcept {
  auto& s = *igmp_;
  std::byte m[8 + wire::record_size + 4 * igmp::query_source_capacity];
  std::size_t len = wire::write_report_header(m, 1);
  len += wire::write_record(m + len, wire::mode_is_include, group,
                            std::span(s.query_sources, s.query_source_count));
  wire::finish_report(std::span(m, len));
  ++stats_.igmp_reports;
  igmp_send(std::span(m, len), wire::all_v3_routers);
}

// --- timers ---------------------------------------------------------------------------------

void stack::igmp_service(time::instant now) noexcept {
  auto& state = *igmp_;
  igmp_update_mode(now);
  const bool v3 = state.compat == igmp::mode::v3;
  record_batch joins, leaves, current;
  auto add = [&](record_batch& b, io::ipv4_address g, std::uint8_t type) {
    b.groups[b.count++] = g;
    if (b.count == std::size(b.groups)) {
      igmp_report(std::span(b.groups, b.count), type);
      b.count = 0;
    }
  };
  // An IGMPv1 or IGMPv2 report, to the group itself (RFC 3376 4.2.14).
  auto older_report = [&](igmp::group& e) {
    std::byte m[wire::size];
    wire::write(m, state.compat == igmp::mode::v1 ? wire::v1_report : wire::v2_report, e.address);
    ++stats_.igmp_reports;
    e.last_reporter = true;
    igmp_send(m, e.address);
  };
  // State changes (5.1): TO_EX for the groups joining, TO_IN for those leaving; in the
  // older modes, a report per join (their leaves go at once, leave_group).
  const time::duration interval = v3 ? igmp::unsolicited_interval : igmp::v2_unsolicited_interval;
  for (auto& e : groups_) {
    if (!e.in_use() || e.reports_left == 0 || now < e.report_at)
      continue;
    if (!v3)
      older_report(e);
    else if (e.leaving)
      add(leaves, e.address, wire::change_to_include);
    else
      add(joins, e.address, wire::change_to_exclude);
    if (--e.reports_left == 0) {
      e.report_at = time::instant::max();
      if (e.leaving)
        e = {};
    } else { // the repeat, at a random time within the Unsolicited Report Interval
      e.report_at = now + time::microseconds(rng_.between(1, interval.count_us()));
    }
  }
  if (joins.count)
    igmp_report(std::span(joins.groups, joins.count), wire::change_to_exclude);
  if (leaves.count)
    igmp_report(std::span(leaves.groups, leaves.count), wire::change_to_include);
  // Answers (5.2): every group's current state for a General Query; a group's own, or the
  // queried sources it receives, for a specific one. Every group here receives from all
  // sources (EXCLUDE {}): IS_EX {} for its state, IS_IN of the queried sources.
  const bool general = now >= state.general_report_at;
  if (general)
    state.general_report_at = time::instant::max();
  for (auto& e : groups_) {
    const bool listening = e.listening() && reportable(e.address);
    if (now >= e.query_at) {
      e.query_at = time::instant::max();
      if (listening && !v3)
        older_report(e);
      else if (listening && e.query_sources && !general)
        igmp_report_sources(e.address);
      else if (listening && !general)
        add(current, e.address, wire::mode_is_exclude);
      if (e.query_sources)
        state.query_source_count = 0; // cleared once reported (5.2)
      e.query_sources = false;
    }
    if (general && listening)
      add(current, e.address, wire::mode_is_exclude);
  }
  if (current.count)
    igmp_report(std::span(current.groups, current.count), wire::mode_is_exclude);
  igmp_note_due();
}

void stack::igmp_update_mode(time::instant now) noexcept {
  auto& s = *igmp_;
  const igmp::mode m = now < s.v1_querier_until   ? igmp::mode::v1
                       : now < s.v2_querier_until ? igmp::mode::v2
                                                  : igmp::mode::v3;
  if (m == s.compat)
    return;
  // RFC 3376 7.2.1: a change of compatibility mode cancels every pending response and
  // retransmission.
  s.compat = m;
  ++s.st.mode_changes;
  s.general_report_at = time::instant::max();
  s.query_source_count = 0;
  for (auto& e : groups_) {
    if (e.leaving) {
      e = {};
      continue;
    }
    e.query_at = time::instant::max();
    e.query_sources = false;
    e.reports_left = 0;
    e.report_at = time::instant::max();
  }
}

void stack::igmp_note_due() noexcept {
  auto& s = *igmp_;
  time::instant t = s.general_report_at;
  for (const auto& e : groups_)
    t = std::min({t, e.report_at, e.query_at});
  // The mode changes back when its Older Version Querier Present timer runs out.
  if (s.compat == igmp::mode::v1)
    t = std::min(t, s.v1_querier_until);
  else if (s.compat == igmp::mode::v2)
    t = std::min(t, s.v2_querier_until);
  s.due = t;
  note_deadline(t);
}

// --- input ----------------------------------------------------------------------------------

void stack::on_igmp(const ip::parsed& pk) noexcept {
  auto& s = *igmp_;
  const auto d = pk.payload;
  const auto type = d.empty() ? 0 : std::to_integer<std::uint8_t>(d[0]);
  if (type == wire::v1_report || type == wire::v2_report) {
    // In the older modes another member's report for a group stops our pending report of
    // it (RFC 2236 3, RFC 3376 7.2.1); an IGMPv3 host does not suppress (7.2.2 MAY).
    if (d.size() < wire::size || ip::checksum(d) != 0 || s.compat == igmp::mode::v3 ||
        (pk.h.source == cfg_.ip.address && !pk.h.source.is_any()))
      return;
    const io::ipv4_address g{load_be32(d.data() + 4)};
    for (auto& e : groups_)
      if (e.listening() && e.address == g) {
        e.query_at = time::instant::max();
        e.reports_left = 0;
        e.report_at = time::instant::max();
        e.last_reporter = false;
      }
    igmp_note_due();
    return;
  }
  if (type != wire::membership_query)
    return; // other types (IGMPv3 reports, Leave Group) are ignored (RFC 3376 4)
  const auto q = wire::parse_query(d);
  // RFC 3376 9.1: an IGMPv2 or IGMPv3 query without Router Alert, and a General Query not
  // to 224.0.0.1, are ignored (SHOULD); an IGMPv1 querier sends no Router Alert.
  if (!q || (q->ver != wire::version::v1 && !ip::has_router_alert(pk.options)) ||
      (q->group.is_any() && pk.h.destination != wire::all_systems)) {
    ++s.st.queries_ignored;
    return;
  }
  on_igmp_query(*q);
  igmp_note_due();
}

void stack::on_igmp_query(const ip::igmp::query& q) noexcept {
  auto& state = *igmp_;
  ++state.st.queries;
  const time::instant now = clock_.now();
  // Older Version Querier Present Timeout (8.12): Robustness Variable times the last Query
  // Interval, plus the Query Response Interval (this query's Max Resp Time).
  const time::duration response = time::milliseconds(std::int64_t{q.max_response_ds} * 100);
  const time::duration older =
      time::seconds(std::int64_t{state.robustness} * state.query_interval_s) + response;
  if (q.ver == wire::version::v1) {
    state.v1_querier_until = now + older;
  } else if (q.ver == wire::version::v2) {
    if (q.group.is_any()) // only a General Query sets it (7.2.1)
      state.v2_querier_until = now + older;
  } else {
    if (q.qrv != 0) // 4.1.6: zero keeps the value in use
      state.robustness = q.qrv;
    if (q.qqi_s != 0)
      state.query_interval_s = q.qqi_s;
  }
  igmp_update_mode(now); // at once (7.2.1)
  // Answer at a random time in (0, Max Resp Time] (5.2): never at once.
  const std::int64_t max_us = std::max<std::int64_t>(std::int64_t{q.max_response_ds} * 100'000, 1);
  if (state.compat != igmp::mode::v3) {
    // The older protocols (RFC 2236 3): each group's report has its own random delay, a
    // sooner pending one kept, so another member's report can suppress it; sources are
    // not theirs.
    for (auto& e : groups_)
      if (e.listening() && reportable(e.address) && (q.group.is_any() || q.group == e.address)) {
        const time::instant at = now + time::microseconds(rng_.between(1, max_us));
        if (at < e.query_at)
          e.query_at = at;
      }
    return;
  }
  const time::instant at = now + time::microseconds(rng_.between(1, max_us));
  // Rule 1: a general answer due sooner covers this query.
  if (state.general_report_at <= at)
    return;
  if (q.group.is_any()) { // rule 2
    state.general_report_at = at;
    return;
  }
  for (auto& e : groups_)
    if (e.listening() && e.address == q.group && reportable(e.address))
      igmp_schedule_group(e, q, at);
}

void stack::igmp_schedule_group(igmp::group& target, const ip::igmp::query& q,
                                time::instant at) noexcept {
  auto& state = *igmp_;
  const bool pending = target.query_at != time::instant::max();
  const bool sourced = q.source_count() != 0;
  auto drop_sources = [&] {
    if (target.query_sources)
      state.query_source_count = 0;
    target.query_sources = false;
  };
  if (!sourced || (pending && !target.query_sources)) {
    drop_sources(); // rule 3 for a Group-Specific Query; rule 4: the full current state
  } else {
    // Rules 3 and 5: record the queried sources, merged with those pending.
    if (!pending)
      drop_sources();
    // The list is free unless another group's pending answer holds it (the count is
    // nonzero exactly while one does).
    const bool slot = target.query_sources || state.query_source_count == 0;
    bool fits = slot;
    if (slot) {
      for (std::size_t i = 0; i < q.source_count() && fits; ++i) {
        const io::ipv4_address src = q.source(i);
        bool known = false;
        for (std::size_t k = 0; k < state.query_source_count; ++k)
          known |= state.query_sources[k] == src;
        if (known)
          continue;
        if (state.query_source_count == igmp::query_source_capacity)
          fits = false;
        else
          state.query_sources[state.query_source_count++] = src;
      }
    }
    if (fits) {
      target.query_sources = true;
    } else { // no room: the group's full current state answers (a superset of the sources)
      ++state.st.query_sources_dropped;
      if (slot)
        state.query_source_count = 0;
      target.query_sources = false;
    }
  }
  if (at < target.query_at)
    target.query_at = at;
}

} // namespace vtr::net
