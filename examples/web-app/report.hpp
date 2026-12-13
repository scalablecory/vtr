// Counters of the M1-path libraries as telemetry groups, for the compositions' periodic or
// exit dumps and the optional /stats route. A reporter is any callable
// emit(std::string_view group, std::span<const vtr::telemetry::counter>). The reporters
// here cover the libraries every composition has; those of the native stack, DHCP, virtio
// and io_uring are in report_net.hpp, so a composition includes only what it links.
#pragma once

#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/telemetry/counters.hpp>

namespace web_app::report {

using vtr::telemetry::counter;

// "pool.<name>": buffers free now, the most ever leased at once, failed acquisitions.
template <class Emit>
void pool(Emit&& emit, std::string_view group, const vtr::buffer_pool& p) {
  const counter c[] = {
      vtr::telemetry::gauge("available", p.available()),
      vtr::telemetry::gauge("count", p.count()),
      vtr::telemetry::peak("high_water", p.stats().high_water_live / p.buffer_size()),
      {"acquire_failures", p.stats().acquire_failures}};
  emit(group, std::span<const counter>(c));
}

template <class Emit>
void executor(Emit&& emit, const vtr::exec::executor& ex) {
  const auto& s = ex.stats();
  const counter c[] = {vtr::telemetry::gauge("live_tasks", s.live_tasks),
                       vtr::telemetry::gauge("armed_timers", ex.armed_timers()),
                       {"timers_armed", s.timers_armed},
                       {"resumed", s.resumed},
                       {"timers_fired", s.timers_fired},
                       {"idle_waits", s.idle_waits},
                       vtr::telemetry::peak("ready_high_water", s.ready_high_water),
                       {"stalls", s.stalls},
                       vtr::telemetry::peak("longest_resume_us", static_cast<std::uint64_t>(
                                                                     s.longest_resume.ns / 1000))};
  emit("exec", std::span<const counter>(c));
}

template <class Emit>
void http(Emit&& emit, const vtr::http::server_stats& s) {
  const counter c[] = {
      {"connections", s.connections},     vtr::telemetry::gauge("active", s.active),
      {"requests", s.requests},           {"bad_requests", s.bad_requests},
      {"timeouts", s.timeouts},           {"rejected", s.rejected_connections},
      {"pipelined", s.pipelined},         {"streamed", s.streamed},
      {"accept_errors", s.accept_errors}, {"oversized_heads", s.oversized_heads},
      {"no_buffer", s.no_buffer}};
  emit("http", std::span<const counter>(c));
}

template <class Emit>
void mdns(Emit&& emit, const vtr::mdns::responder_stats& s) {
  const counter c[] = {{"received", s.received},
                       {"queries", s.queries},
                       {"answered_multicast", s.answered_multicast},
                       {"answered_unicast", s.answered_unicast},
                       {"legacy_unicast", s.legacy_unicast},
                       {"suppressed", s.suppressed},
                       {"rate_limited", s.rate_limited},
                       {"probes", s.probes},
                       {"announcements", s.announcements},
                       {"conflicts", s.conflicts},
                       {"malformed", s.malformed},
                       {"send_failures", s.send_failures}};
  emit("mdns", std::span<const counter>(c));
}

// Writes telemetry text lines (format version 2) through a sink (stderr, serial).
struct to_sink {
  vtr::telemetry::sink_fn sink;
  void* ctx = nullptr;
  void operator()(std::string_view group, std::span<const counter> c) const {
    vtr::telemetry::dump(group, c, sink, ctx);
  }
};

// The same lines into an HTTP response body; false once the buffer is full.
struct to_response {
  vtr::http::response* rs;
  bool ok = true;
  void operator()(std::string_view group, std::span<const counter> cs) {
    for (const counter& c : cs) {
      char line[vtr::telemetry::max_line];
      ok = ok && rs->write({line, vtr::telemetry::format_line(group, c, line)});
    }
  }
};

// Calls dump() every `period` until `stop`: the images' counter dumps (the twins run it
// too). Arming its timer cannot fail (decision 0092; finding P13B-C2 was a dump loop that
// ended for good at the first timer the old bounded heap refused).
template <class Dump>
vtr::task<void> every(vtr::exec::executor& ex, vtr::time::duration period, Dump dump,
                      vtr::io::cancel_token stop) {
  while (co_await ex.sleep_for(period, stop)) // fails only when canceled
    dump();
}

} // namespace web_app::report
