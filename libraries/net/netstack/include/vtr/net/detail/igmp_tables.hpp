// The native stack's IGMP host state (RFC 3376, stack_igmp.cpp): the group table's entries
// and what the interface keeps besides them. A sized_stack holds both when its limits give
// it groups; the stack reaches the IGMP code only through the entry points the first join
// installs (stack::join_group), so a program that joins no IPv4 group links none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {
class stack;
} // namespace vtr::net

namespace vtr::net::igmp {

// One group's interface state (RFC 3376 3.2): a whole-group join, EXCLUDE mode with no
// sources, and its pending reports. `address` any(): a free entry. Legal flag states:
// `leaving` (the entry stays only for its leave reports and no longer accepts the group)
// excludes `query_sources` and a pending query answer.
struct group {
  io::ipv4_address address{};
  bool leaving = false;
  // A pending answer to a Group-and-Source-Specific Query names the sources in
  // state::query_sources (5.2 rules 3, 5).
  bool query_sources = false;
  // IGMPv2 compatibility (RFC 2236 3): ours was the last report of the group heard, so
  // leaving sends a Leave Group.
  bool last_reporter = false;
  std::uint8_t reports_left = 0;                  // State-Change Reports still to send (5.1)
  time::instant report_at = time::instant::max(); // the next of them
  time::instant query_at = time::instant::max();  // the group timer (5.2)
  [[nodiscard]] bool in_use() const noexcept { return !address.is_any(); }
  [[nodiscard]] bool listening() const noexcept { return in_use() && !leaving; }
};

// The sources of a pending answer to a Group-and-Source-Specific Query: one group at a
// time has them; another group's, or more than fit, make that answer the group's full
// state (RFC 3376 9.1: a host records only a limited number of sources).
inline constexpr std::size_t query_source_capacity = 8;

// Group records in one IGMPv3 report: more go in further reports (RFC 3376 4.2.16). 32
// records of 8 octets keep a report well inside the minimum IPv4 MTU's 576 octets.
inline constexpr std::size_t records_per_report = 32;

// Defaults (RFC 3376 8): Robustness Variable (8.1), Query Interval (8.2), Unsolicited
// Report Interval (8.11; RFC 2236 8.10's for the older versions), and IGMPv1's Max Resp
// Time (7.2.1).
inline constexpr std::uint8_t default_robustness = 2;
inline constexpr std::uint32_t default_query_interval_s = 125;
inline constexpr time::duration unsolicited_interval = time::seconds(1);
inline constexpr time::duration v2_unsolicited_interval = time::seconds(10);
inline constexpr std::uint32_t v1_max_response_ds = 100;

// Host Compatibility Mode (7.2.1).
enum class mode : std::uint8_t { v1 = 1, v2 = 2, v3 = 3 };

// IGMP's counters, beside stack_stats' igmp_reports and igmp_leaves.
struct stats {
  // Queries processed; queries ignored (invalid, a v2 or v3 one without Router Alert, a
  // General Query not to 224.0.0.1: RFC 3376 7.1, 9.1); source-specific answers that fell
  // back to the group's full state for want of room; Host Compatibility Mode changes.
  std::uint64_t queries = 0, queries_ignored = 0, query_sources_dropped = 0, mode_changes = 0;
};

// What the interface keeps besides the groups. The entry points are null until the first
// join installs them (stack::join_group); the core calls them only through these.
struct state {
  void (*input)(stack&, const ip::parsed&) noexcept = nullptr;
  void (*service)(stack&, time::instant) noexcept = nullptr;
  void (*readdress)(stack&) noexcept = nullptr;           // the interface address changed
  time::instant due = time::instant::max();               // the earliest of every IGMP timer
  time::instant general_report_at = time::instant::max(); // the interface timer (5.2)
  // The Older Version Querier Present timers (7.2.1); the mode follows from them.
  time::instant v1_querier_until{}, v2_querier_until{};
  mode compat = mode::v3;
  // From the last IGMPv3 query that gave them (4.1.6, 4.1.7): the retransmission count
  // and the Older Version Querier Present Timeout (8.12).
  std::uint8_t robustness = default_robustness;
  std::uint8_t query_source_count = 0;
  std::uint32_t query_interval_s = default_query_interval_s;
  io::ipv4_address query_sources[query_source_capacity]{};
  stats st{};
};

// A stack without groups keeps none of it.
struct no_state {};

} // namespace vtr::net::igmp
