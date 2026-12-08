// Deterministic simulation core: virtual clock, seeded randomness, totally ordered events
// (by time, then insertion order) and an event trace whose hash identifies a run.
// Same seed + same inputs => same trace. Hosted-only (uses the standard library heap).
#pragma once

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sim {

// xoshiro256** seeded through splitmix64.
class rng {
public:
  explicit rng(std::uint64_t seed) noexcept {
    for (auto& w : s_) {
      seed += 0x9e3779b97f4a7c15ull;
      std::uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
      z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
      w = z ^ (z >> 31);
    }
  }
  std::uint64_t next() noexcept {
    std::uint64_t r = rotl(s_[1] * 5, 7) * 9, t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return r;
  }
  std::uint64_t below(std::uint64_t n) noexcept { return n ? next() % n : 0; }
  bool chance(double p) noexcept {
    return p > 0 && static_cast<double>(next() >> 11) * 0x1p-53 < p;
  }

private:
  static std::uint64_t rotl(std::uint64_t x, int k) noexcept { return (x << k) | (x >> (64 - k)); }
  std::uint64_t s_[4];
};

class world {
public:
  explicit world(std::uint64_t seed = 1) : rng_(seed) {}
  world(const world&) = delete;
  world& operator=(const world&) = delete;

  [[nodiscard]] vtr::time::instant now() const noexcept { return now_; }
  rng& random() noexcept { return rng_; }

  void at(vtr::time::instant when, std::function<void()> fn);
  void after(vtr::time::duration d, std::function<void()> fn) { at(now_ + d, std::move(fn)); }

  // event_source: runs every event due at the current time. True if any ran.
  bool poll();
  // blocking_event_source: advances virtual time to the next event or `deadline`,
  // whichever is first, then runs what is due. Never blocks the host.
  void wait(vtr::time::instant deadline);

  // Starts `t` and drives events until it finishes. False if the simulation runs out of
  // events first (deadlock) or virtual time passes `limit`.
  bool run(vtr::task<void> t, vtr::time::duration limit = vtr::time::seconds(24 * 3600));

  [[nodiscard]] std::size_t pending_events() const noexcept { return events_.size(); }
  [[nodiscard]] vtr::time::instant next_event() const noexcept {
    return events_.empty() ? vtr::time::instant::max() : events_.front().when;
  }

  // Trace: every component records what it did; the hash summarises a run for replay checks.
  void trace(std::string_view kind, std::uint64_t a = 0, std::uint64_t b = 0) noexcept;
  [[nodiscard]] std::uint64_t trace_hash() const noexcept { return hash_; }
  [[nodiscard]] std::uint64_t trace_count() const noexcept { return trace_count_; }
  void set_trace_sink(
      std::function<void(vtr::time::instant, std::string_view, std::uint64_t, std::uint64_t)>
          sink) {
    sink_ = std::move(sink);
  }

private:
  struct event {
    vtr::time::instant when;
    std::uint64_t seq;
    std::function<void()> fn;
  };
  struct later {
    bool operator()(const event& a, const event& b) const noexcept {
      return a.when != b.when ? a.when > b.when : a.seq > b.seq;
    }
  };
  bool run_due();

  vtr::time::instant now_{};
  rng rng_;
  std::vector<event> events_;
  std::uint64_t seq_ = 0;
  std::uint64_t hash_ = 0xcbf29ce484222325ull;
  std::uint64_t trace_count_ = 0;
  std::function<void(vtr::time::instant, std::string_view, std::uint64_t, std::uint64_t)> sink_;
};

// The world's clock, satisfying vtr::time::clock.
class virtual_clock {
public:
  explicit virtual_clock(world& w) noexcept : w_(&w) {}
  [[nodiscard]] vtr::time::instant now() const noexcept { return w_->now(); }

private:
  world* w_;
};

static_assert(vtr::time::clock<virtual_clock>);

// The simulator's entropy source: deterministic for a seed, so secrets (ISN keys, DHCP
// xids, mDNS delays) replay exactly. Passes the shared entropy contract.
using entropy = vtr::random::seeded_source;

} // namespace vtr::sim
