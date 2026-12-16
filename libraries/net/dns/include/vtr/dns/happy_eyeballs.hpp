// Happy Eyeballs version 2 (RFC 8305), its decisions alone: which address to try next and
// when, given the lookups' answers, the attempts' ends and the time, passed in. No I/O: the
// dual-stack dns::connector (connect.hpp) runs the lookups and the attempts and asks this
// what to do after each event.
//
// - Section 3: both lookups are in flight at once (the driver asks AAAA, then A). A
//   positive AAAA answer lets the attempts start at once; a positive A answer while AAAA
//   is still pending waits the Resolution Delay for it; a negative AAAA answer starts with
//   what A gave. An answer that comes once attempts are running joins the addresses not
//   yet tried (section 6).
// - Section 4: the addresses are sorted by RFC 6724 section 6's rules that need no source
//   address (rule 6, the default policy table's precedence; rule 8, the smaller scope;
//   rule 10, the order received), then the families interleaved with a First Address
//   Family Count of one. Rules 1 to 5, 7 and 9 compare the source address each
//   destination would use, which the connector's stream source does not give: they are
//   not applied (README, "Not supported").
// - Section 5: one attempt starts at a time, the next a Connection Attempt Delay after the
//   last while attempts are in flight, or 10 ms after the last once none is (the floor
//   section 5 sets: a subsequent attempt never within 10 ms of the previous one). The
//   first attempt established wins; the driver cancels the rest and the lookups.
// A name that does not exist (NXDOMAIN, or a host name that is not valid) ends the
// connect at once when no address has come (RFC 8020 2: the name has no records of any
// type).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns {

// The timing of a racing connect (RFC 8305 8's configurable values).
struct happy_eyeballs_config {
  // How long a positive A answer waits for the AAAA one (section 3; at most
  // max_attempt_delay, a bound of ours: the RFC gives none).
  time::duration resolution_delay = time::milliseconds(50);
  // From the start of one attempt to the next while it is in flight (section 5), from
  // min_attempt_delay to max_attempt_delay.
  time::duration attempt_delay = time::milliseconds(250);
  // Section 5's Minimum and Maximum Connection Attempt Delay.
  static constexpr time::duration min_attempt_delay = time::milliseconds(100);
  static constexpr time::duration max_attempt_delay = time::seconds(2);
  // Section 5's floor: no attempt starts within this of the previous one.
  static constexpr time::duration min_attempt_gap = time::milliseconds(10);

  // A connector with settings outside these ranges tries no address (connect_failed).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return resolution_delay >= time::duration::zero() && resolution_delay <= max_attempt_delay &&
           attempt_delay >= min_attempt_delay && attempt_delay <= max_attempt_delay;
  }
};

// RFC 6724 2.1's default policy table: the precedence of `destination` (an IPv4 one
// mapped, 3.2), from the longest prefix that matches.
[[nodiscard]] constexpr unsigned
destination_precedence(const io::ipv6_address& destination) noexcept {
  const io::ipv6_address& d = destination;
  if (d.is_loopback()) // ::1/128
    return 50;
  if (d.is_v4_mapped()) // ::ffff:0:0/96
    return 35;
  if (d.matches(io::ipv6_address{}, 96)) // ::/96, IPv4-compatible
    return 1;
  if (d.group(0) == 0x2001 && d.group(1) == 0) // 2001::/32, Teredo
    return 5;
  if (d.group(0) == 0x2002) // 2002::/16, 6to4
    return 30;
  if (d.group(0) == 0x3ffe) // 3ffe::/16, the 6bone
    return 1;
  if (d.bytes[0] == 0xfe && (d.bytes[1] & 0xc0) == 0xc0) // fec0::/10, site-local
    return 1;
  if ((d.bytes[0] & 0xfe) == 0xfc) // fc00::/7, unique local
    return 3;
  return 40; // ::/0
}

// The scope of `destination` (RFC 6724 3.1 and 3.2, RFC 4291 2.5.3 and 2.7): 2 for
// link-local (fe80::/10, ::1; IPv4's 127/8 and 169.254/16 mapped), 5 for site-local
// (fec0::/10), a multicast address's own, else 14 (global).
[[nodiscard]] constexpr unsigned destination_scope(const io::ipv6_address& destination) noexcept {
  constexpr unsigned link = 2, site = 5, global = 14;
  const io::ipv6_address& d = destination;
  if (d.is_v4_mapped()) {
    const io::ipv4_address v4 = d.v4();
    return v4.is_loopback() || (v4.octet(0) == 169 && v4.octet(1) == 254) ? link : global;
  }
  if (d.is_multicast())
    return d.multicast_scope();
  if (d.is_link_local() || d.is_loopback())
    return link;
  if (d.bytes[0] == 0xfe && (d.bytes[1] & 0xc0) == 0xc0)
    return site;
  return global;
}

// One racing connect's state (the header comment): answers and attempt ends go in, and
// next() says what to do. Single-use; every call is O(addresses) and noexcept.
class happy_eyeballs {
public:
  static constexpr std::size_t capacity = 2 * max_addresses; // both families' answers
  static constexpr std::size_t aaaa = 0, a = 1;              // a lookup's index

  // What the driver does next.
  struct step {
    // The action.
    enum kind : std::uint8_t {
      start,      // start an attempt to `to` now (counted in flight already)
      wait_until, // nothing to do before `at`, unless an answer or an attempt's end comes
      wait,       // nothing to do until an answer or an attempt's end
      done,       // the connect is over: won(), or found() says why not
    } what = done;
    io::ipv6_endpoint to{};
    time::instant at{};
  };

  // `port` goes with every address; `enabled` false tries none (an invalid configuration).
  happy_eyeballs(const happy_eyeballs_config& cfg, std::uint16_t port, bool enabled) noexcept
      : cfg_(cfg), port_(port), enabled_(enabled) {}

  // Lookup `index`'s answer (aaaa or a), at `now`. An answer after the connect is over
  // (won, or the name does not exist) is ignored: the driver canceled that lookup.
  void answered(std::size_t index, const result& answer, time::instant now) noexcept;

  // What to do at `now`; a start is counted as an attempt in flight.
  [[nodiscard]] step next(time::instant now) noexcept;

  // An attempt next() started has ended, with a connection or not. The first connection
  // wins; a later one is a loser the driver closes (`won()` was already true).
  void attempt_ended(bool connected) noexcept {
    --in_flight_;
    won_ = won_ || connected;
  }

  [[nodiscard]] bool won() const noexcept { return won_; }
  // Addresses the answers gave (0: why is in the lookups' codes).
  [[nodiscard]] std::size_t found() const noexcept { return found_; }
  [[nodiscard]] bool pending(std::size_t index) const noexcept { return pending_[index]; }
  // Lookup `index`'s code, when it answered before the connect was over.
  [[nodiscard]] bool answered_in_time(std::size_t index) const noexcept { return counted_[index]; }
  [[nodiscard]] status code(std::size_t index) const noexcept { return codes_[index]; }
  // The addresses not yet tried, in the order they will be (for tests).
  [[nodiscard]] std::size_t untried() const noexcept { return untried_count_; }
  [[nodiscard]] io::ipv6_endpoint untried(std::size_t place) const noexcept {
    return untried_[place];
  }

private:
  [[nodiscard]] bool over() const noexcept { return won_ || gone_; }
  // Sorts the untried addresses (RFC 6724 rules 6, 8 and 10) and interleaves the families,
  // the first family the other than the last attempt's once one started.
  void order() noexcept;

  happy_eyeballs_config cfg_;
  std::uint16_t port_;
  bool enabled_;
  std::array<io::ipv6_endpoint, capacity> untried_{}; // [0, untried_count_): next first
  std::size_t untried_count_ = 0;
  std::size_t found_ = 0;     // addresses received
  std::size_t in_flight_ = 0; // attempts started and not ended
  std::array<bool, 2> pending_{true, true};
  std::array<bool, 2> counted_{}; // answered before the connect was over
  std::array<status, 2> codes_{};
  bool gone_ = false;    // the name does not exist and no address came
  bool won_ = false;     // an attempt connected
  bool started_ = false; // an attempt started (last_start_ and last_v4_ hold)
  bool last_v4_ = false; // the last attempt's address was IPv4 (mapped)
  time::instant a_at_{}; // when the A answer came, if it came first
  time::instant last_start_{};
};

inline void happy_eyeballs::answered(std::size_t index, const result& answer,
                                     time::instant now) noexcept {
  pending_[index] = false;
  if (over())
    return;
  counted_[index] = true;
  codes_[index] = answer.code;
  if (answer.code != status::ok || answer.count == 0) {
    gone_ = found_ == 0 && (answer.code == status::no_such_name || answer.code == status::bad_name);
    return;
  }
  for (std::size_t i = 0; i < answer.count && untried_count_ < capacity; ++i)
    untried_[untried_count_++] = {
        index == aaaa ? answer.v6(i) : io::ipv6_address::mapped(answer.v4(i)), port_};
  found_ += answer.count;
  if (index == a)
    a_at_ = now;
  order();
}

inline happy_eyeballs::step happy_eyeballs::next(time::instant now) noexcept {
  if (over())
    return {};
  if (enabled_ && untried_count_ > 0) {
    time::instant earliest = now;
    if (!started_ && pending_[aaaa]) // section 3: the addresses are A's, AAAA not in
      earliest = a_at_ + cfg_.resolution_delay;
    else if (started_)
      earliest = last_start_ + (in_flight_ > 0 ? cfg_.attempt_delay : cfg_.min_attempt_gap);
    if (now < earliest)
      return {.what = step::wait_until, .at = earliest};
    const io::ipv6_endpoint to = untried_[0];
    for (std::size_t i = 1; i < untried_count_; ++i)
      untried_[i - 1] = untried_[i];
    --untried_count_;
    ++in_flight_;
    started_ = true;
    last_start_ = now;
    last_v4_ = to.is_v4();
    return {.what = step::start, .to = to};
  }
  if (in_flight_ > 0 || pending_[aaaa] || pending_[a])
    return {.what = step::wait};
  return {};
}

inline void happy_eyeballs::order() noexcept {
  // Rule 6, then rule 8, then the order received (rule 10): a stable insertion sort.
  const auto before = [](const io::ipv6_endpoint& x, const io::ipv6_endpoint& y) noexcept {
    const unsigned px = destination_precedence(x.address()),
                   py = destination_precedence(y.address());
    if (px != py)
      return px > py;
    return destination_scope(x.address()) < destination_scope(y.address());
  };
  for (std::size_t i = 1; i < untried_count_; ++i)
    for (std::size_t j = i; j > 0 && before(untried_[j], untried_[j - 1]); --j)
      std::swap(untried_[j], untried_[j - 1]);
  // Section 4's interleaving: the families alternate, each in its sorted order, from the
  // first address's family, or the other than the last attempt's once one started.
  std::array<io::ipv6_endpoint, capacity> sorted = untried_;
  bool v4_turn = started_ ? !last_v4_ : sorted[0].is_v4();
  std::size_t next_v6 = 0, next_v4 = 0;
  for (std::size_t out = 0; out < untried_count_; ++out, v4_turn = !v4_turn) {
    while (next_v6 < untried_count_ && sorted[next_v6].is_v4())
      ++next_v6;
    while (next_v4 < untried_count_ && !sorted[next_v4].is_v4())
      ++next_v4;
    const bool take_v4 = next_v6 == untried_count_ || (v4_turn && next_v4 < untried_count_);
    untried_[out] = sorted[take_v4 ? next_v4++ : next_v6++];
  }
}

} // namespace vtr::dns
