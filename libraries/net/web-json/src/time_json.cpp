// The NTP clock as JSON: time_json.hpp.
#include <vtr/web/time_json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vtr/json/bind.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/web/time_page.hpp>

namespace vtr::web {
namespace {

// The writer of every result up to 64 levels (json.hpp's write_body uses the same type).
using writer = json_detail::response_writer<1>;

// The status's objects, written member by member (the header comment's shape).
void server_member(writer& out, const io::ipv6_endpoint& server) noexcept {
  std::array<char, io::ipv6_endpoint::text_max> text;
  out.key("server");
  out.value(std::string_view(text.data(), format_server(server, text)));
}

void system_object(writer& out, const vtr::ntp::system_snapshot& system) noexcept {
  constexpr double ppm = 1e6;
  out.begin_object();
  out.key("synchronized");
  out.value(system.synchronized);
  out.key("stratum");
  out.value(std::uint32_t{system.stratum});
  out.key("leap");
  out.value(std::uint32_t{system.leap});
  out.key("poll_log2_s");
  out.value(std::int32_t{system.poll});
  out.key("offset_s");
  out.value(system.offset);
  out.key("jitter_s");
  out.value(system.jitter);
  out.key("frequency_ppm");
  out.value(system.frequency * ppm);
  out.key("root_delay_s");
  out.value(system.root_delay);
  out.key("root_dispersion_s");
  out.value(system.root_dispersion);
  if (system.since_update.has_value()) {
    out.key("since_update_s");
    out.value(*system.since_update);
  }
  if (system.system_peer.has_value()) {
    out.key("system_peer");
    out.value(*system.system_peer);
  }
  out.key("sources");
  out.value(system.sources);
  out.key("steps");
  out.value(system.steps);
  out.key("updates");
  out.value(system.updates);
  out.end_object();
}

void source_object(writer& out, const time_source& source) noexcept {
  const vtr::ntp::source_snapshot& state = source.state;
  out.begin_object();
  server_member(out, source.server);
  out.key("state");
  out.value(vtr::ntp::name(state.state));
  out.key("reach");
  out.value(std::uint32_t{state.reach});
  out.key("stratum");
  out.value(std::uint32_t{state.stratum});
  out.key("leap");
  out.value(std::uint32_t{state.leap});
  out.key("poll_log2_s");
  out.value(std::int32_t{state.poll});
  if (state.has_sample) {
    out.key("offset_s");
    out.value(state.offset);
    out.key("delay_s");
    out.value(state.delay);
    out.key("dispersion_s");
    out.value(state.dispersion);
    out.key("jitter_s");
    out.value(state.jitter);
  }
  out.key("root_delay_s");
  out.value(state.root_delay);
  out.key("root_dispersion_s");
  out.value(state.root_dispersion);
  out.key("sent");
  out.value(state.sent);
  out.key("accepted");
  out.value(state.accepted);
  out.key("kisses");
  out.value(state.kisses);
  out.key("since_added_s");
  out.value(source.since_added);
  out.end_object();
}

void replaced_object(writer& out, const replaced_time_source& row) noexcept {
  out.begin_object();
  server_member(out, row.server);
  out.key("ago_s");
  out.value(row.ago);
  out.key("why");
  out.value(vtr::ntp::name(row.why));
  out.end_object();
}

void pool_object(writer& out, const vtr::ntp::pool_stats& pool) noexcept {
  const std::uint64_t vtr::ntp::pool_stats::* const members[] = {
      &vtr::ntp::pool_stats::lookups,
      &vtr::ntp::pool_stats::lookup_failures,
      &vtr::ntp::pool_stats::added,
      &vtr::ntp::pool_stats::replaced_unreachable,
      &vtr::ntp::pool_stats::replaced_refused,
      &vtr::ntp::pool_stats::replaced_unselected,
      &vtr::ntp::pool_stats::duplicates,
      &vtr::ntp::pool_stats::held_out,
      &vtr::ntp::pool_stats::short_answers,
      &vtr::ntp::pool_stats::unheld,
      &vtr::ntp::pool_stats::blocked,
  };
  constexpr std::string_view names[] = {
      "lookups",
      "lookup_failures",
      "added",
      "replaced_unreachable",
      "replaced_refused",
      "replaced_unselected",
      "duplicates",
      "held_out",
      "short_answers",
      "unheld",
      "blocked",
  };
  static_assert(std::size(names) == std::size(members));
  out.begin_object();
  for (std::size_t i = 0; i < std::size(names); ++i) {
    out.key(names[i]);
    out.value(pool.*members[i]);
  }
  out.end_object();
}

} // namespace

time_reading reading(const wall_time& time) noexcept {
  time_reading out;
  out.quality = json_name(time.quality);
  // format_time's text is the time, a space and the quality: the time alone is wanted.
  std::array<char, 64> text{};
  const std::string_view written = format_time(time, text);
  (void)out.time.assign(written.substr(0, written.find(' ')));
  if (time.quality != time_quality::rtc) {
    out.stratum = time.stratum;
    out.offset_s = time.offset;
    out.since_sync_s = time.since_sync;
  }
  return out;
}

void json_detail::write_time_status(http::response& rs, const time_status& status) noexcept {
  writer out{response_sink{&rs}};
  out.begin_object();
  if (status.name != nullptr) {
    out.key("name");
    out.value(std::string_view(status.name));
  }
  out.key("wanted");
  out.value(status.wanted);
  if (status.now.has_value()) {
    out.key("time");
    vtr::json::write(out, reading(*status.now));
  }
  out.key("system");
  system_object(out, clock_system(status)); // the page's view: the clock's from its step
  out.key("sources");
  out.begin_array();
  for (std::size_t i = 0; i < status.source_count; ++i)
    source_object(out, status.sources[i]);
  out.end_array();
  out.key("replaced");
  out.begin_array();
  for (std::size_t i = 0; i < status.replaced_count; ++i)
    replaced_object(out, status.replaced[i]);
  out.end_array();
  out.key("pool");
  pool_object(out, status.pool);
  out.end_object();
  json_detail::finish_body(rs, out);
}

time_status time_status_json(wall_clock& clock) noexcept { return clock.status(); }

} // namespace vtr::web
