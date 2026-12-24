// The full NTP client's protocol core (RFC 5905 9 to 13, decision 0056), sans-I/O: up to
// N associations, each with its own poll interval, reach register, outstanding request
// and clock filter; on every reply the fit associations go through selection,
// clustering and combining (select.hpp) and, when the system peer has a new sample, the
// combined offset disciplines the clock (discipline.hpp). The driver (full_client.hpp)
// moves the datagrams; a test or a simulation can drive this directly.
//
// Per association:
// - Requests carry a random transmit timestamp (the nonce a reply must echo, as in the
//   SNTP client) from `engine_config::seed`. One request is outstanding per association;
//   a new one replaces it, so a late reply to the old one is ignored.
// - The reach register (RFC 5905 13) shifts at every request and records each reply.
//   Three polls in a row without a reply shift an empty stage into the filter.
// - Polling starts with a burst (RFC 5905 13.2's IBURST): `burst` requests
//   `burst_interval` apart, then, while there is no system peer, one more for each left
//   unanswered, `burst_extra` at most: selection needs four samples, so a single loss
//   would otherwise leave the clock unset until the next poll. With a system peer nothing
//   is made up: samples seconds after a step tell the discipline little of the frequency
//   and slow its settling. Polling then follows the system poll exponent between
//   `min_poll` and `max_poll`. A source that stops answering backs off: after
//   `unreach_polls` polls without a reply its exponent grows by one per further poll, up
//   to `max_poll`. A poll answered by a source with fewer than `burst` replies in its
//   reach register starts another burst for those it lacks, while there is no system peer
//   and unless the server ever sent a RATE kiss: BCOUNT (8) requests a poll interval at
//   most, the poll included. A RATE kiss ends the burst and raises the source's floor
//   by one; DENY and RSTR end the association (RFC 5905 7.4); another kiss is ignored. A
//   server that says it is unsynchronized is unfit until it says otherwise.
// - Loop detection: a server whose reference ID is ours (`own_reference_id`, the
//   composition's address) synchronizes to us and is unfit.
//
// The clock: stored offsets move with it. Before each reply is used, every filter is
// shifted by the discipline's frequency estimate over the time since the last event, and
// by each step, so offsets taken at different times are compared at one time. A step
// moves every time kept (sample times, the last event and update) with the clock.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

#include <vtr/ntp/client.hpp>
#include <vtr/ntp/discipline.hpp>
#include <vtr/ntp/filter.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/ntp/select.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::ntp {

struct engine_config {
  // Keys the nonces (as client_config::seed). From the platform entropy source; no
  // default, so a composition that forgets it does not compile.
  random::key seed;
  discipline_config discipline{};
  int min_poll = 6;            // log2 s: 64 s (RFC 5905 MINPOLL is 4)
  int max_poll = 10;           // log2 s: 1024 s (RFC 5905 MAXPOLL is 17)
  unsigned burst = 4;          // 0: no burst
  unsigned burst_extra = 4;    // with `burst`, RFC 5905's BCOUNT (8) requests at most
  double burst_interval = 2.0; // s
  unsigned unreach_polls = 8;
  std::int8_t precision = -20;        // log2 s of the local clock's reading
  std::size_t min_sources = 1;        // RFC 5905 MINSANE: survivors needed to discipline
  std::uint32_t own_reference_id = 0; // 0: no loop check
  // Each source's bias (its asymmetry against the others) is learned once the
  // discipline's frequency standard deviation is below this.
  double bias_frequency_sigma = 1e-6;
  // The system poll grows only once the frequency standard deviation is below this.
  double poll_frequency_sigma = 1e-7;

  // Refuses a discipline that is not valid, polls outside 0 <= min_poll <= max_poll <=
  // max_poll_limit, a burst interval, a bias or a poll sigma that is not positive and
  // finite, and no unreach polls or sources. An engine with an invalid config adds no
  // association (`engine::add` returns nullopt), so it sends nothing.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return discipline.valid() && min_poll >= 0 && min_poll <= max_poll &&
           max_poll <= max_poll_limit && positive_finite(burst_interval) && unreach_polls > 0 &&
           min_sources > 0 && positive_finite(bias_frequency_sigma) &&
           positive_finite(poll_frequency_sigma);
  }
  static constexpr int max_poll_limit = 17; // RFC 5905 MAXPOLL, log2 s
};

struct association_stats {
  std::uint64_t sent = 0, accepted = 0, ignored = 0, kisses = 0, unsynchronized = 0;
  std::uint64_t misses = 0;
  std::uint64_t interleaved = 0; // replies used in interleaved mode
};

struct engine_stats {
  std::uint64_t replies = 0, ignored = 0, selections = 0, no_majority = 0;
  std::uint64_t clock_updates = 0, steps = 0, held = 0, refused = 0;
};

// What a reply did.
struct reply_outcome {
  verdict::kind what = verdict::ignore;
  std::optional<adjustment> adjust; // apply it to the clock now
  // The reply was the burst's last, started a burst or is a RATE kiss: the next request is
  // due `interval` from now, not when it was after the last request.
  bool reschedule = false;
};

// `Interleaved`: client-server interleaved mode (RFC 9769 2, chrony's xleave). After a
// valid reply, a request's origin is the server's receive timestamp of that reply and
// its receive and transmit fields are two random nonces. A reply echoing the transmit
// nonce is basic; one echoing the receive nonce is interleaved: its transmit timestamp
// is when the server's previous reply actually left, and the offset and delay are those
// of the previous exchange (RFC 9769's first set: T1 our previous transmit, T2 the
// server's previous receive, T3 that reply's transmit, T4 our receive of it), moved to
// now with the clock. Our transmit times are taken after each send (`transmitted`). A
// kiss or invalid reply keeps the state, four polls without a reply or a step of the
// clock drop it (the next request is basic). A server that never answers interleaved is
// used in basic mode. Without it an association has no such fields.
//
// The member functions' bodies are in detail/engine_impl.hpp and detail/engine_select.hpp,
// included at the end.
template <std::size_t N, bool Interleaved = false>
class engine {
  static_assert(N >= 1 && N <= 64, "engine: 1 to 64 associations");

public:
  explicit constexpr engine(const engine_config& c) noexcept
      : cfg_(c), rng_(c.seed), discipline_(c.discipline), poll_(c.min_poll) {}

  // A new association, polled at once (with a burst). nullopt when all N are in use, or
  // when the config is not valid (`engine_config::valid`).
  constexpr std::optional<std::size_t> add() noexcept;
  // Ends association i; its slot is free again. When it was the system peer there is none
  // until the next selection (RFC 5905 11.2: the clock is not updated through it).
  constexpr void remove(std::size_t i) noexcept {
    a_[i] = association{};
    if (have_peer_ && sys_peer_ == i)
      have_peer_ = false;
  }

  // The request association i sends now, the local clock reading `t1`; a previous one
  // still unanswered is a miss. nullopt: none (the association is unused or refused, our
  // clock has no UTC, or it was to make up for a lost one of the burst and another source
  // became the system peer first); `interval` says when to ask again.
  constexpr std::optional<packet> request(std::size_t i, instant t1,
                                          const leap_table& leaps) noexcept;

  // The request association i sent last left at `when` (read after the send completed,
  // or a driver timestamp): its T1.
  constexpr void transmitted(std::size_t i, instant when) noexcept {
    if (a_[i].outstanding)
      a_[i].t1 = when;
  }

  // Seconds from association i's request to its next, unless a reply reschedules it
  // (reply_outcome::reschedule).
  [[nodiscard]] constexpr double interval(std::size_t i) const noexcept;

  // A reply from association i's server, received at local time t4.
  constexpr reply_outcome reply(std::size_t i, const packet& p, instant t4,
                                const leap_table& leaps) noexcept;

  // The composition's address as a reference ID, set after the engine is made.
  constexpr void set_own_reference_id(std::uint32_t id) noexcept { cfg_.own_reference_id = id; }

  // State for a server built on this clock (RFC 5905's system variables): synchronized
  // once the discipline has an update and a system peer (none from the request that finds
  // the system peer's reach register empty until a selection picks one), stratum one more than the
  // peer's, the root delay and dispersion through it, its reference ID as given by
  // set_reference_id (the driver gives the peer's IPv4 address).
  [[nodiscard]] constexpr server_status status(instant now) const noexcept;
  constexpr void set_reference_id(std::size_t i, std::uint32_t id) noexcept { a_[i].peer_id = id; }

  [[nodiscard]] constexpr const clock_discipline& discipline() const noexcept {
    return discipline_;
  }
  [[nodiscard]] constexpr const engine_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] constexpr int poll() const noexcept { return poll_; }
  [[nodiscard]] constexpr bool has_system_peer() const noexcept { return have_peer_; }
  [[nodiscard]] constexpr std::size_t system_peer() const noexcept { return sys_peer_; }
  [[nodiscard]] constexpr double system_offset() const noexcept { return sys_offset_; }
  [[nodiscard]] constexpr double system_jitter() const noexcept { return sys_jitter_; }
  [[nodiscard]] constexpr std::uint8_t leap() const noexcept {
    return have_peer_ ? a_[sys_peer_].leap : std::uint8_t{3};
  }

  // Per-association views.
  [[nodiscard]] constexpr bool used(std::size_t i) const noexcept { return a_[i].used; }
  [[nodiscard]] constexpr bool refused(std::size_t i) const noexcept { return a_[i].refused; }
  [[nodiscard]] constexpr std::uint8_t reach(std::size_t i) const noexcept { return a_[i].reach; }
  [[nodiscard]] constexpr candidate::verdict verdict_of(std::size_t i) const noexcept {
    return a_[i].verdict;
  }
  [[nodiscard]] constexpr const clock_filter& filter(std::size_t i) const noexcept {
    return a_[i].filter;
  }
  [[nodiscard]] constexpr const association_stats& stats(std::size_t i) const noexcept {
    return a_[i].stats;
  }
  [[nodiscard]] constexpr bool outstanding(std::size_t i, timestamp origin) const noexcept;
  // The root distance of association i at `now` (RFC 5905 A.5.5.2).
  [[nodiscard]] constexpr double root_distance(std::size_t i, instant now) const noexcept;

  // An association's state at `now` (snapshot.hpp): unused, refused, unfit (its last reply
  // said unsynchronized, or RFC 5905 A.5.5.2's fit fails), unreachable (its reach empty for
  // unreach_polls polls after the burst), pending (no reply in its reach yet, or no
  // filter output), else the verdict of the last selection.
  [[nodiscard]] constexpr source_state state_of(std::size_t association_index,
                                                instant now) const noexcept;
  // An association's variables at `now`, and the system's (snapshot.hpp).
  [[nodiscard]] constexpr source_snapshot source(std::size_t association_index,
                                                 instant now) const noexcept;
  [[nodiscard]] constexpr system_snapshot system(instant now) const noexcept;

private:
  struct xleave_state {
    bool have_prev = false;
    timestamp prev_rx{}, rx_nonce{};
    instant prev_t1{}, prev_t4{};
  };
  struct no_xleave {};
  struct association {
    bool used = false, refused = false, outstanding = false, synchronized = false;
    bool asked_in_burst = false; // the last request was one of a burst's, not a poll
    std::uint8_t reach = 0;
    // Of the burst: its requests still to send, the lost ones to make up for after them,
    // and how many more losses may be made up for. All 0: the burst has ended.
    unsigned burst_left = 0, burst_lost = 0, burst_extra = 0;
    unsigned unreach = 0;
    int poll = 6, floor = 6;
    timestamp nonce{};
    instant t1{};
    std::uint8_t stratum = 0, leap = 0;
    std::uint32_t reference_id = 0, peer_id = 0;
    double root_delay = 0.0, root_dispersion = 0.0;
    double bias = 0.0; // its samples' mean departure from the discipline (s)
    std::uint64_t bias_n = 0;
    clock_filter filter{};
    candidate::verdict verdict = candidate::verdict::falseticker;
    association_stats stats{};
    [[no_unique_address]] std::conditional_t<Interleaved, xleave_state, no_xleave> x{};
  };

  // The next request, if one is needed, is `burst_interval` after the last.
  [[nodiscard]] static constexpr bool in_burst(const association& a) noexcept {
    return a.burst_left > 0 || a.burst_lost > 0 || a.burst_extra > 0;
  }
  // Ends the burst once its own requests are sent and nothing is to be made up for: none
  // was lost, or there is a system peer.
  constexpr void end_burst(association& a) const noexcept {
    if (a.burst_left == 0 && (have_peer_ || (a.burst_lost == 0 && !a.outstanding)))
      a.burst_lost = a.burst_extra = 0;
  }

  // Moves every stored offset to `now` with the clock's estimated frequency error.
  constexpr void advance(instant now) noexcept;

  [[nodiscard]] constexpr bool fit(const association& a, instant now) const noexcept;

  // Selection after association `from` got the sample `o`.
  // Defined in detail/engine_select.hpp.
  constexpr std::optional<adjustment> clock_select(instant now, std::size_t from,
                                                   const observation& o, bool took) noexcept;

  // RFC 5905 A.5.5.6 (clock_adjust's poll rule): a residual within PGATE jitters counts
  // towards a longer poll, a larger one twice as fast towards a shorter.
  constexpr void poll_adjust(double offset, double jitter) noexcept;

  engine_config cfg_;
  random::generator rng_;
  clock_discipline discipline_;
  std::array<association, N> a_{};
  engine_stats stats_{};
  int poll_;
  int count_ = 0;
  bool have_event_ = false, have_peer_ = false;
  instant event_{}, updated_{};
  std::size_t sys_peer_ = 0;
  double sys_offset_ = 0.0, sys_jitter_ = 0.0;
};

} // namespace vtr::ntp

#include <vtr/ntp/detail/engine_impl.hpp>   // IWYU pragma: export
#include <vtr/ntp/detail/engine_select.hpp> // IWYU pragma: export
