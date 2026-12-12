// The stack's IPv6 multicast listener side (decision 0043): the group table and MLDv2
// reports and queries (RFC 3810), with MLDv1 compatibility (RFC 2710). Reached only through
// the IPv6 hooks, so a stack without IPv6 links none of it.
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;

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

} // namespace vtr::net
