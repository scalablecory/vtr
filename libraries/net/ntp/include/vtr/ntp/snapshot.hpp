// What the full client's state is at one moment, as values (decision 0108, amendment A2):
// the system variables (RFC 5905 11.2, the ones `ntpq -c rv` and chrony's `tracking`
// show) and each association's (RFC 5905 9.1, `ntpq -p` and chrony's `sources`), with
// the state selection gave it. Nothing here formats: a composition renders the numbers
// (an HTML page, JSON, a log line). Also the association events the full client reports
// to `on_event` (full_client.hpp), which name these states.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace vtr::ntp {

// An association's state, best last: what a snapshot shows and an event changes. The
// marks chrony's `sources` prints are in the comments.
enum class source_state : std::uint8_t {
  unused,      // no server in this slot
  pending,     // no reply yet, or none in the last polls but not yet unreachable ('?')
  unreachable, // no reply for engine_config::unreach_polls polls after its burst ('?')
  refused,     // a DENY or RSTR kiss ended it (RFC 5905 7.4): no more requests
  unfit,       // answering, but unfit to select (RFC 5905 A.5.5.2: unsynchronized,
               // stratum 16, a loop, too far a root distance)
  falseticker, // fit, but outside the intersection (RFC 5905 11.2.1) ('x')
  outlier,     // a truechimer the cluster algorithm discarded (11.2.2) ('-')
  combined,    // a survivor combined into the offset (11.2.3) ('+')
  selected,    // the system peer ('*')
};

// The name of a state, for a composition's rendering ("selected", ...).
[[nodiscard]] constexpr const char* name(source_state state) noexcept {
  constexpr const char* names[] = {"unused",      "pending", "unreachable", "refused", "unfit",
                                   "falseticker", "outlier", "combined",    "selected"};
  return names[static_cast<std::size_t>(state)];
}

// One association (RFC 5905 9.1's peer variables and the clock filter's output, 10).
// Times in seconds.
struct source_snapshot {
  source_state state = source_state::unused;
  std::uint8_t reach = 0;   // the reach register (RFC 5905 13): bit 0 the last poll
  std::uint8_t stratum = 0; // the server's, from its last reply (0: none yet)
  std::uint8_t leap = 3;    // likewise (3: none yet, or unsynchronized)
  std::int8_t poll = 0;     // log2 s of its current poll interval
  bool has_sample = false;  // the filter has an output: offset to jitter are its
  double offset = 0.0;      // the filter's offset: the server's time minus ours
  double delay = 0.0;       // its round-trip delay
  double dispersion = 0.0;  // its dispersion now (RFC 5905 10: grows at PHI)
  double jitter = 0.0;      // its RMS jitter
  double root_delay = 0.0;  // the server's, to its primary reference
  double root_dispersion = 0.0;
  std::uint64_t sent = 0, accepted = 0, kisses = 0; // its requests and the replies used
};

// The system variables (RFC 5905 11.2). Times in seconds.
struct system_snapshot {
  bool synchronized = false; // the clock has been disciplined, through a system peer
  std::uint8_t stratum = 16; // one more than the system peer's (16: unsynchronized)
  std::uint8_t leap = 3;     // the system peer's leap indicator (3: none)
  std::int8_t poll = 0;      // log2 s: the system poll exponent
  double offset = 0.0;       // the combined offset at the last selection, less a step since
  double jitter = 0.0;       // the system jitter (RFC 5905 11.2.3)
  double frequency = 0.0;    // the frequency correction applied, s/s (x1e6: ppm)
  double root_delay = 0.0;   // through the system peer (what a server would send)
  double root_dispersion = 0.0;
  std::optional<double> since_update;     // since the last clock update; nullopt: none yet
  std::optional<std::size_t> system_peer; // its association
  std::size_t sources = 0;                // associations in use
  std::uint64_t steps = 0, updates = 0;   // the discipline's
};

// The full client at one moment: the system, and each of its N associations with the
// server it polls (unused slots have source_state::unused and a default endpoint).
template <class Endpoint, std::size_t N>
struct sync_snapshot {
  system_snapshot system{};
  std::array<source_snapshot, N> sources{};
  std::array<Endpoint, N> servers{};
};

// An association event, given to full_client's `on_event` (decision 0108 item 24): an
// association's state changed (`from` to `to`; a server added is from `unused`, one
// removed to `unused`), or its server sent a kiss-o'-death (`kiss_code`: RATE, DENY,
// RSTR or another, RFC 5905 7.4; DENY and RSTR also change its state to `refused`), or a
// request was successfully sent (`queried`, only `association` is meaningful), or the
// server's reply to it was taken (`replied`: `association`, and the association's filtered
// `offset` and `delay` after it, when `has_sample`). A query is `queried` and then
// `replied`, or `queried` again with no `replied` between when no reply came.
struct association_event {
  // Which event: a state change, a kiss, a successfully sent request, or its reply.
  enum class kind : std::uint8_t { state, kiss, queried, replied };
  kind what = kind::state;
  std::size_t association = 0;
  source_state from = source_state::unused, to = source_state::unused;
  std::uint32_t kiss_code = 0;
  bool has_sample = false; // replied: the filter has an output (offset and delay below)
  double offset = 0.0;     // replied: the filter's offset, s (the server's time minus ours)
  double delay = 0.0;      // replied: its round-trip delay, s
};

} // namespace vtr::ntp
