// The bodies of engine.hpp's state machine (vtr/linklocal/engine.hpp, which declares them
// with their contracts). Part of engine.hpp, which includes it at its end; included first,
// it includes engine.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/linklocal/engine.hpp> // IWYU pragma: keep

namespace vtr::linklocal {

namespace detail {
// The MAC as one word, for hashing.
constexpr std::uint64_t mac_word(io::mac_address mac) noexcept {
  std::uint64_t w = 0;
  for (const std::uint8_t b : mac.bytes)
    w = (w << 8) | b;
  return w;
}
// A fixed key for the first candidate: the same MAC gives the same address on every host
// and every start (a constant, not a secret: RFC 3927 2.1 asks for a seed derived from the
// MAC).
inline constexpr random::key first_key{0x6c696e6b6c6f6361ull, 0x6c5f666972737421ull};
inline constexpr std::uint64_t candidates_purpose = 0x63616e6469646174ull;
} // namespace detail

inline io::ipv4_address first_candidate(io::mac_address mac) noexcept {
  const std::uint64_t words[1] = {detail::mac_word(mac)};
  const std::uint64_t h = random::siphash24_words(detail::first_key, words);
  return {first_address.value + static_cast<std::uint32_t>(h % address_count)};
}

inline engine::engine(const engine_config& config)
    : times_(config.times),
      rng_(
          random::derive(random::key{config.seed.k0 ^ detail::mac_word(config.mac), config.seed.k1},
                         detail::candidates_purpose)),
      candidate_(first_candidate(config.mac)) {
  if (!config.valid())
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
}

inline void engine::start(time::instant now) noexcept {
  if (state_ != state::idle)
    return;
  state_ = state::waiting;
  sent_ = 0;
  at_ = first_wait(now);
}

inline bool engine::stop() noexcept {
  const bool was_bound = state_ == state::bound;
  state_ = state::idle;
  at_ = time::instant::max();
  return was_bound;
}

inline void engine::lost(time::instant now) noexcept {
  if (state_ != state::bound)
    return;
  next_candidate(now);
}

inline void engine::next_candidate(time::instant now) noexcept {
  ++stats_.conflicts;
  candidate_ = {first_address.value + rng_.below(address_count)};
  state_ = state::waiting;
  sent_ = 0;
  // 2.2.1 counts the conflicts of trying to acquire an address: one that was held for
  // RATE_LIMIT_INTERVAL ends that (and is by itself one address per interval).
  if (bound_at_ != time::instant::max() && now - bound_at_ >= times_.rate_limit_interval)
    recent_conflicts_ = 0;
  bound_at_ = time::instant::max();
  ++recent_conflicts_;
  // The process repeats with the new address, PROBE_WAIT's random delay first; from
  // MAX_CONFLICTS on, one new address per RATE_LIMIT_INTERVAL instead.
  if (recent_conflicts_ >= times_.max_conflicts) {
    ++stats_.rate_limited;
    at_ = now + times_.rate_limit_interval;
  } else {
    at_ = first_wait(now);
  }
}

inline action engine::interrupted(time::instant now) noexcept {
  if (!in_series())
    return {action::kind::none, candidate_, at_};
  ++stats_.interrupted;
  // Never sooner than a whole PROBE_WAIT (nor zero, so a long series of another prober's is
  // waited out, not spun on), and never sooner than a rate limit's wait already set.
  const time::instant again =
      now + (times_.probe_wait < times_.probe_max ? times_.probe_max : times_.probe_wait);
  if (state_ != state::waiting || at_ < again)
    at_ = again;
  state_ = state::waiting;
  sent_ = 0;
  return {action::kind::none, candidate_, at_};
}

inline time::instant engine::first_wait(time::instant now) noexcept {
  return now + time::microseconds(rng_.between(0, times_.probe_wait.count_us()));
}

inline time::instant engine::probe_gap(time::instant now) noexcept {
  return now +
         time::microseconds(rng_.between(times_.probe_min.count_us(), times_.probe_max.count_us()));
}

inline action engine::step(time::instant now, bool conflict) noexcept {
  if ((state_ == state::probing || state_ == state::claiming) && conflict) {
    next_candidate(now); // 2.2.1: the address is in use by another host
    return {action::kind::retry, candidate_, at_};
  }
  if (now < at_) // idle and bound wait for instant::max()
    return {action::kind::none, candidate_, at_};
  if (state_ == state::claiming) { // ANNOUNCE_WAIT passed without a conflict
    state_ = state::bound;
    bound_at_ = now;
    at_ = time::instant::max();
    ++stats_.claimed;
    return {action::kind::bind, candidate_, at_};
  }
  // waiting or probing: the next probe
  state_ = state::probing;
  ++sent_;
  ++stats_.probes;
  if (sent_ == times_.probe_num) {
    state_ = state::claiming;
    at_ = now + times_.announce_wait;
  } else {
    at_ = probe_gap(now);
  }
  return {action::kind::probe, candidate_, at_};
}

} // namespace vtr::linklocal
