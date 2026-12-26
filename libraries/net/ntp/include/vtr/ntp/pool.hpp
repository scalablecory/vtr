// A server name as a pool of independent sources (decision 0108, amendment A1), as
// chrony's `pool` directive does: the name's addresses (`pool.ntp.org` answers a few
// random servers per lookup, with a short TTL) each become an association of one
// full_client (full_client.hpp), so every one takes part in selection on its own (RFC
// 5905 11.2: intersection, clustering, combining), never one server with fallbacks.
//
// `pool::run` keeps up to `pool_config::servers` associations, one per distinct address:
// - It resolves the name while it has fewer, and adds each address not already polled and
//   not held out: one a DENY or RSTR kiss ended is held for the pool's life (RFC 5905 7.4:
//   stop sending packets to that server), any other replaced one for `hold_out`. The
//   holds are a table of `Held` entries, apart from the `replaced()` ring: an entry is
//   reused only once its `hold_out` has ended, and never while refused. A replacement that
//   finds no free entry is not held (`pool_stats::unheld`), but for a refusal, which takes
//   the oldest entry not refused instead; a refusal finding every entry refused cannot be
//   remembered, so the pool then adds no address again (`refusals_full()`), rather than
//   risk polling a refused one. A lookup that fails waits `min_retry`, doubling to
//   `max_retry`, never retried at once; one that gave too few new addresses is asked again
//   once its TTL has ended (no sooner than `min_retry`), so a pool with fewer good servers
//   than `servers` runs with what it has (`pool_stats::short_answers` counts it).
// - It replaces a source (removes its association; a lookup finds the next) that is
//   unreachable (no reply for engine_config::unreach_polls polls after its burst), that a
//   DENY or RSTR kiss ended (RFC 5905 7.4), or that stays unfit or a falseticker for
//   `unselected_polls` of its polls in a row. A RATE kiss slows only its own source (the
//   engine's).
// - It looks every `check` for sources to replace; the client's own poll schedule is
//   unchanged. Each addition and replacement goes to `on_change`, and the last `Held`
//   replacements are kept with when and why (`replaced()`), for a status page.
//
// `Name`: `resolve_all(std::span<endpoint> out, token)` awaits to an optional of something
// with `count` (the addresses written to `out`, with the NTP port) and `expires` (an
// instant: when the answer's TTL ends); nullopt when the lookup failed. `dns::named_pool`
// is one. Nothing here parses: the name's answer is the resolver's.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ntp {

// How a pool keeps its sources (the header comment); copied into the pool.
struct pool_config {
  std::size_t servers = 4;       // sources kept at once (at most the client's N)
  unsigned unselected_polls = 8; // a source unfit or a falseticker this many polls is replaced
  time::duration hold_out = time::seconds(3600); // a replaced address is not taken again
                                                 // (a refused one: never)
  time::duration check = time::seconds(32);      // how often the sources are looked at
  time::duration min_retry = time::seconds(64);  // a failed lookup's first wait; doubles
  time::duration max_retry = time::seconds(1024);

  // Refuses no servers, no unselected polls, and waits that are not positive or out of
  // order. A pool with an invalid config adds no server.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return servers > 0 && unselected_polls > 0 && check > time::duration::zero() &&
           min_retry > time::duration::zero() && min_retry <= max_retry;
  }
};

// Why a source was replaced.
enum class replace_reason : std::uint8_t { unreachable, refused, unselected };

// The name of a reason, for a composition's rendering ("unreachable", ...).
[[nodiscard]] constexpr const char* name(replace_reason why) noexcept {
  constexpr const char* names[] = {"unreachable", "refused", "unselected"};
  return names[static_cast<std::size_t>(why)];
}

// What a pool did: its lookups, and the addresses it added, replaced and passed over.
struct pool_stats {
  std::uint64_t lookups = 0, lookup_failures = 0;
  std::uint64_t added = 0;
  std::uint64_t replaced_unreachable = 0, replaced_refused = 0, replaced_unselected = 0;
  std::uint64_t duplicates = 0;    // answered addresses already polled
  std::uint64_t held_out = 0;      // answered addresses refused, or replaced within hold_out
  std::uint64_t short_answers = 0; // lookups that left the pool under `servers`
  std::uint64_t unheld = 0;        // replacements the full hold table could not hold out
  std::uint64_t blocked = 0;       // answered addresses not taken: refusals_full() (the header)
};

// A source replaced: its server, when (the timer clock) and why.
template <class Endpoint>
struct replaced_source {
  Endpoint server{};
  time::instant when{};
  replace_reason why = replace_reason::unreachable;
  bool used = false; // false: an empty entry
};

// A change the pool made, to `on_change`: a server added (association `association`), or
// replaced (removed from it, `why`).
template <class Endpoint>
struct pool_event {
  // Which change.
  enum class kind : std::uint8_t { added, replaced };
  kind what = kind::added;
  std::size_t association = 0;
  Endpoint server{};
  replace_reason why = replace_reason::unreachable;
};

// The pool over `client` (a full_client) and `name`, on `timers` (the client's). Each
// must outlive the pool; `run` is the only writer of the client's associations while it
// runs. `Held`: replacements remembered, both in the hold table and in replaced().
template <class Client, class Name, io::timer_service Timers, std::size_t Held = 8>
class pool {
public:
  using lives_on_network = void; // net::needs_network
  using endpoint = typename Client::endpoint;
  static constexpr std::size_t slots = Client::slots;
  using on_change_fn = void (*)(void* ctx, const pool_event<endpoint>&) noexcept;

  pool(Client& client, Name& pool_name, Timers& timers, const pool_config& cfg,
       pool_stats& stats) noexcept
      : client_(&client), name_(&pool_name), timers_(&timers), cfg_(cfg), stats_(&stats) {}

  // Keeps the pool until `stop` (the header comment); `on_change` (may be null) hears of
  // each addition and replacement.
  vtr::task<void> run(on_change_fn on_change, void* ctx, io::cancel_token stop) {
    if (!cfg_.valid())
      co_return;
    std::array<endpoint, slots> found{};
    time::duration retry = cfg_.min_retry;
    while (!stop.requested()) {
      time::instant now = timers_->now();
      sweep(now, on_change, ctx);
      if (client_->servers() < wanted() && !(now < next_lookup_)) {
        ++stats_->lookups;
        const auto answer = co_await name_->resolve_all(std::span<endpoint>(found), stop);
        if (stop.requested())
          co_return;
        now = timers_->now();
        if (!answer) {
          ++stats_->lookup_failures;
          next_lookup_ = now + retry;
          retry = retry * 2 > cfg_.max_retry ? cfg_.max_retry : retry * 2;
        } else {
          retry = cfg_.min_retry;
          const std::size_t count = answer->count < slots ? answer->count : slots;
          take(std::span<const endpoint>(found.data(), count), now, on_change, ctx);
          // Too few: ask again when this answer ends (a cache gives it back until then).
          const time::instant again = now + cfg_.min_retry;
          next_lookup_ = answer->expires < again ? again : answer->expires;
          if (client_->servers() < wanted())
            ++stats_->short_answers;
        }
      }
      time::instant until = now + cfg_.check;
      if (client_->servers() < wanted() && next_lookup_ < until)
        until = next_lookup_;
      co_await io::pause_until(*timers_, until, stop);
    }
  }

  // The last replacements, a ring whose oldest entry is overwritten first (entries with
  // `used` false are empty); next_replaced() is the slot the next one takes, so the newest
  // is the one before it.
  [[nodiscard]] const std::array<replaced_source<endpoint>, Held>& replaced() const noexcept {
    return held_;
  }
  [[nodiscard]] std::size_t next_replaced() const noexcept { return next_held_; }
  // When an association's server was added (the timer clock), for a status page.
  [[nodiscard]] time::instant added_at(std::size_t association_index) const noexcept {
    return added_[association_index];
  }
  [[nodiscard]] const pool_config& config() const noexcept { return cfg_; }
  // When run asks the name again while it has fewer than `servers` sources (the timer
  // clock): after a failed lookup the end of its backoff (min_retry doubling to
  // max_retry), after an answer its expiry (at least min_retry on). Before the first
  // lookup, and while one is in flight, an instant not after now.
  [[nodiscard]] time::instant next_lookup() const noexcept { return next_lookup_; }
  // The hold table filled with refused addresses and another was refused: the pool adds no
  // address again (the header comment).
  [[nodiscard]] bool refusals_full() const noexcept { return refusals_full_; }

private:
  // An address held out: refused (for the pool's life), or replaced at `when`.
  struct hold {
    endpoint server{};
    time::instant when{};
    bool refused = false;
    bool used = false; // false: an empty entry
  };

  [[nodiscard]] bool live(const hold& h, time::instant now) const noexcept {
    return h.used && (h.refused || now - h.when < cfg_.hold_out);
  }
  [[nodiscard]] std::size_t wanted() const noexcept {
    return cfg_.servers < slots ? cfg_.servers : slots;
  }
  [[nodiscard]] bool polled(const endpoint& e) const noexcept {
    for (std::size_t i = 0; i < slots; ++i)
      if (client_->state().used(i) && client_->server(i) == e)
        return true;
    return false;
  }
  [[nodiscard]] bool held(const endpoint& e, time::instant now) const noexcept {
    for (const auto& h : holds_)
      if (live(h, now) && h.server == e)
        return true;
    return false;
  }

  // Holds `e` out (the header comment): an entry free or past its hold_out, else for a
  // refusal the oldest entry not refused.
  void remember(const endpoint& e, time::instant now, bool refused) noexcept {
    hold* slot = nullptr;
    hold* oldest = nullptr;
    for (auto& h : holds_) {
      if (!live(h, now)) {
        slot = &h;
        break;
      }
      if (!h.refused && (oldest == nullptr || h.when < oldest->when))
        oldest = &h;
    }
    if (slot == nullptr && refused)
      slot = oldest;
    if (slot == nullptr) {
      ++stats_->unheld;
      if (refused)
        refusals_full_ = true;
      return;
    }
    *slot = {.server = e, .when = now, .refused = refused, .used = true};
  }

  // Adds the answer's addresses that are new, until the pool is full.
  void take(std::span<const endpoint> answer, time::instant now, on_change_fn on_change,
            void* ctx) noexcept {
    for (const endpoint& e : answer) {
      if (client_->servers() >= wanted())
        return;
      if (polled(e)) {
        ++stats_->duplicates;
        continue;
      }
      if (held(e, now)) {
        ++stats_->held_out;
        continue;
      }
      if (refusals_full_) {
        ++stats_->blocked;
        continue;
      }
      const auto i = client_->add_server(e);
      if (!i)
        return;
      ++stats_->added;
      added_[*i] = now;
      good_sent_[*i] = 0;
      if (on_change != nullptr)
        on_change(ctx, pool_event<endpoint>{.what = pool_event<endpoint>::kind::added,
                                            .association = *i,
                                            .server = e,
                                            .why = replace_reason::unreachable});
    }
  }

  // Replaces each source that is refused, unreachable, or unselected too long.
  void sweep(time::instant now, on_change_fn on_change, void* ctx) noexcept {
    for (std::size_t i = 0; i < slots; ++i) {
      if (!client_->state().used(i))
        continue;
      const std::uint64_t sent = client_->state().stats(i).sent;
      replace_reason why{};
      switch (client_->state_of(i)) {
      case source_state::refused:
        why = replace_reason::refused;
        ++stats_->replaced_refused;
        break;
      case source_state::unreachable:
        why = replace_reason::unreachable;
        ++stats_->replaced_unreachable;
        break;
      case source_state::unfit:
      case source_state::falseticker:
        if (sent - good_sent_[i] < cfg_.unselected_polls)
          continue;
        why = replace_reason::unselected;
        ++stats_->replaced_unselected;
        break;
      default: // pending, outlier, combined, selected
        good_sent_[i] = sent;
        continue;
      }
      const endpoint e = client_->server(i);
      if (on_change != nullptr)
        on_change(ctx, pool_event<endpoint>{.what = pool_event<endpoint>::kind::replaced,
                                            .association = i,
                                            .server = e,
                                            .why = why});
      client_->remove_server(i);
      remember(e, now, why == replace_reason::refused);
      held_[next_held_] = {.server = e, .when = now, .why = why, .used = true};
      next_held_ = (next_held_ + 1) % Held;
    }
  }

  Client* client_;
  Name* name_;
  Timers* timers_;
  pool_config cfg_;
  pool_stats* stats_;
  std::array<replaced_source<endpoint>, Held> held_{}; // a ring; next_held_ is the oldest
  std::size_t next_held_ = 0;
  std::array<hold, Held> holds_{};               // the addresses held out; remember() writes them
  bool refusals_full_ = false;                   // a refusal found holds_ all refused: add no more
  time::instant next_lookup_{};                  // run's next lookup (next_lookup()); run sets it
  std::array<time::instant, slots> added_{};     // when each association's server was added
  std::array<std::uint64_t, slots> good_sent_{}; // its requests when it was last selectable
};

} // namespace vtr::ntp
