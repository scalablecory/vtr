// IPv4 link-local address configuration (RFC 3927), sans-I/O (decision 0112): which
// address to try, when to probe it, when it is claimed, and what a conflict changes. Time
// is passed in; the driver (agent.hpp) sends the probes, configures the address and
// sleeps until the time step() returns. A test or a simulation can drive this directly.
//
// The sequence (RFC 3927 2.2 to 2.4, constants from section 9):
// - start(): wait a random time up to PROBE_WAIT, then PROBE_NUM probes PROBE_MIN to
//   PROBE_MAX apart, then ANNOUNCE_WAIT; a conflict seen at any point (the stack's probe
//   series: another host claimed the address or probed for it, 2.2.1) counts and starts
//   again, PROBE_WAIT first, with the next candidate.
// - Then bind: the driver configures the address, and the stack announces it
//   (ANNOUNCE_NUM announcements ANNOUNCE_INTERVAL apart, 2.4) and defends it (2.5 (b):
//   once per DEFEND_INTERVAL, the address given up at a second conflict within it).
// - lost(): the stack gave the address up; it counts as a conflict and the next
//   candidate is probed.
// - After MAX_CONFLICTS conflicts, a new candidate is probed at most once per
//   RATE_LIMIT_INTERVAL (2.2.1). An address held for that long begins the count anew.
//
// Candidates are uniform over 169.254.1.0 to 169.254.254.255 (2.1). The first is a hash
// of the MAC alone, so a host takes the same address each time it starts on a quiet link;
// later ones come from a generator keyed by the MAC and `engine_config::seed`, so two
// hosts whose first candidates collide still diverge.
#pragma once

#include <cstdint>
#include <vtr/io/address.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::linklocal {

// The prefix 169.254/16 (RFC 3927 2.1) and the part of it a host may take: its first and
// last 256 addresses are reserved.
inline constexpr io::ipv4_address first_address = io::ipv4_address::from_octets(169, 254, 1, 0);
inline constexpr io::ipv4_address last_address = io::ipv4_address::from_octets(169, 254, 254, 255);
inline constexpr std::uint32_t address_count = last_address.value - first_address.value + 1;

// Whether `address` is in 169.254/16.
constexpr bool is_link_local(io::ipv4_address address) noexcept {
  return (address.value >> 16) == 0xa9feu;
}

// RFC 3927 section 9's constants, which it says are not for users to configure: the
// fields exist so a test can shorten them, and valid() refuses what would break the
// sequence. ANNOUNCE_NUM and ANNOUNCE_INTERVAL are the stack's (its configure() announces
// twice, 2 s apart), DEFEND_INTERVAL the stack's defence.
struct timing {
  time::duration probe_wait = time::seconds(1);
  unsigned probe_num = 3;
  time::duration probe_min = time::seconds(1);
  time::duration probe_max = time::seconds(2);
  time::duration announce_wait = time::seconds(2);
  unsigned max_conflicts = 10;
  time::duration rate_limit_interval = time::seconds(60);
};

// The engine's configuration, copied into it.
struct engine_config {
  // Keys the candidates after the first (with the MAC). From the platform entropy source;
  // no default, so a composition that forgets it does not compile.
  random::key seed;
  io::mac_address mac{};
  timing times{};

  // Refuses no probes, a negative wait, a minimum probe spacing over its maximum, and a
  // zero spacing (back-to-back probes).
  [[nodiscard]] bool valid() const noexcept {
    return times.probe_num != 0 && times.probe_wait.ns >= 0 && times.probe_min.ns > 0 &&
           times.probe_min.ns <= times.probe_max.ns && times.announce_wait.ns >= 0 &&
           times.rate_limit_interval.ns >= 0;
  }
};

// Where the engine is in the sequence (the header comment).
enum class state : std::uint8_t {
  idle,     // not started, or stopped
  waiting,  // until the first probe (PROBE_WAIT, or the rate limit)
  probing,  // probes sent, more to send
  claiming, // the last probe sent, ANNOUNCE_WAIT running
  bound     // the address is the interface's
};

// The engine's counters since construction (stats()).
struct engine_stats {
  std::uint64_t probes = 0;       // probes asked of the driver
  std::uint64_t conflicts = 0;    // candidates given up while probing, and bound addresses lost
  std::uint64_t claimed = 0;      // addresses bound
  std::uint64_t rate_limited = 0; // attempts delayed by the rate limit
  std::uint64_t interrupted = 0;  // series started again: another prober held the stack's
};

// What the driver does now (step()'s result), then it sleeps until `next` or until an
// event (stop, the address lost).
struct action {
  // What the driver does.
  enum class kind : std::uint8_t {
    none,  // nothing now
    probe, // send one probe for `address` (the first starts a probe series)
    retry, // the series found a conflict: end it (the next candidate is waiting)
    bind   // end the series and configure `address`
  };
  kind what = kind::none;
  io::ipv4_address address{};
  time::instant next = time::instant::max();
};

// The state machine (the header comment). Single-threaded: its driver's core only.
class engine {
public:
  // Throws: invalid_argument (`invalid_argument`) when `config` is not valid().
  explicit engine(const engine_config& config);

  [[nodiscard]] state current() const noexcept { return state_; }
  // The candidate being probed, or the bound address.
  [[nodiscard]] io::ipv4_address address() const noexcept { return candidate_; }
  [[nodiscard]] const engine_stats& stats() const noexcept { return stats_; }

  // Begins claiming at `now` from idle (the current candidate kept: after a stop the host
  // tries the same address first). Does nothing in any other state.
  void start(time::instant now) noexcept;
  // Back to idle. True when the address was bound: the driver unconfigures it.
  bool stop() noexcept;
  // The stack gave the bound address up to another host (2.5): the next candidate.
  void lost(time::instant now) noexcept;
  // What to do at `now`; `conflict` is the stack's probe series' verdict so far.
  action step(time::instant now, bool conflict) noexcept;
  // In place of step() while claiming: another prober holds the stack's probe series (a
  // DHCP client probing a lease) or replaced this one's, so its verdict is not this
  // candidate's. The same candidate is probed again from the start, no sooner than
  // PROBE_WAIT and PROBE_MAX after `now` (not a conflict: RFC 3927 2.2.1 counts only
  // another host's claim or probe). Does nothing when idle or bound.
  action interrupted(time::instant now) noexcept;
  // Whether a probe series runs or is about to (waiting, probing or claiming).
  [[nodiscard]] bool in_series() const noexcept {
    return state_ == state::waiting || state_ == state::probing || state_ == state::claiming;
  }

private:
  void next_candidate(time::instant now) noexcept;
  time::instant first_wait(time::instant now) noexcept; // PROBE_WAIT's random delay
  time::instant probe_gap(time::instant now) noexcept;  // PROBE_MIN to PROBE_MAX

  timing times_;
  random::generator rng_;
  io::ipv4_address candidate_;
  state state_ = state::idle;
  unsigned sent_ = 0;             // probes sent for this candidate
  unsigned recent_conflicts_ = 0; // since an address was last held for a rate limit interval
  time::instant bound_at_ = time::instant::max(); // the last bind; max after a conflict
  time::instant at_ = time::instant::max();       // when the current state next acts
  engine_stats stats_{};
};

// The first candidate for `mac` (the header comment): the same for a MAC every time.
inline io::ipv4_address first_candidate(io::mac_address mac) noexcept;

} // namespace vtr::linklocal

#include <vtr/linklocal/detail/engine_impl.hpp> // IWYU pragma: export
