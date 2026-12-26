// The full NTP client (decision 0056): the engine's associations over one datagram
// socket. One coroutine sends each association's request when it is due and, between
// sends, receives: a reply is routed to the association whose server sent it and whose
// outstanding request it echoes (source and origin timestamp), so any number of requests
// are in flight on the socket at once. Each adjustment the engine makes goes to the
// composition's callback, which applies it to the clock `Clock` reads (a step and a new
// frequency correction; `steered_clock` below is one such clock). Generic over any
// io::datagram_socket, io::timer_service and TAI clock, as the SNTP client is.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ntp/client.hpp>
#include <vtr/ntp/engine.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/clock_map.hpp>

namespace vtr::ntp {

struct full_client_stats {
  std::uint64_t sent = 0, received = 0, unknown_source = 0, adjustments = 0;
  std::uint64_t no_buffer = 0, socket_errors = 0;
};

enum class full_client_end : std::uint8_t { canceled };

template <io::datagram_socket Socket, io::timer_service Timers, tai_clock Clock, std::size_t N = 8,
          class Frames = vtr::alloc::default_pool, bool Interleaved = false>
class full_client {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using lives_on_network = void; // net::needs_network
  using endpoint = typename Socket::endpoint_type;
  static constexpr std::size_t slots = N; // associations at most
  using on_adjust_fn = void (*)(void* ctx, const adjustment&) noexcept;
  using on_event_fn = void (*)(void* ctx, const association_event&) noexcept;

  full_client(Socket& s, Timers& t, Clock& c, const leap_table& leaps, buffer_pool& pool,
              const engine_config& cfg, full_client_stats& stats,
              Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), clock_(&c), leaps_(&leaps), pool_(&pool), stats_(&stats),
        engine_(cfg), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // A server to poll; `reference_id` is what a server built on this clock reports when
  // this one is its system peer (an IPv4 server's address). nullopt when N are in use.
  std::optional<std::size_t> add_server(endpoint ep, std::uint32_t reference_id = 0) noexcept {
    auto i = engine_.add();
    if (!i)
      return i;
    ep_[*i] = ep;
    engine_.set_reference_id(*i, reference_id);
    due_[*i] = timers_->now();
    if (wake_ != nullptr) // run is waiting for the next request due: poll this one now
      wake_->request_cancel();
    return i;
  }
  // Stops polling a server (a pool member that went away); its slot is free again.
  void remove_server(std::size_t i) noexcept { engine_.remove(i); }

  // The server an association polls (the last one it polled, once removed).
  [[nodiscard]] const endpoint& server(std::size_t association_index) const noexcept {
    return ep_[association_index];
  }
  // An association's state now (engine::state_of).
  [[nodiscard]] source_state state_of(std::size_t association_index) const noexcept {
    return engine_.state_of(association_index, clock_->tai_now());
  }
  // The associations in use.
  [[nodiscard]] std::size_t servers() const noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < N; ++i)
      n += engine_.used(i) ? 1 : 0;
    return n;
  }
  // When the next request is due (the timer clock): the earliest of the associations that
  // still poll; time::instant::max() when none does.
  [[nodiscard]] time::instant next_due() const noexcept {
    time::instant next = time::instant::max();
    for (std::size_t i = 0; i < N; ++i)
      if (engine_.used(i) && !engine_.refused(i) && due_[i] < next)
        next = due_[i];
    return next;
  }

  // Polls and disciplines until `stop`. Each adjustment goes to `on_adjust` before the
  // next datagram is handled. A failed receive or send (no buffer, a socket error) waits
  // until the next request is due, not spinning.
  vtr::task<full_client_end> run(on_adjust_fn on_adjust, void* ctx, io::cancel_token stop) {
    return loop<false>(on_adjust, nullptr, ctx, stop);
  }
  // run(), and each association event (snapshot.hpp's association_event) to `on_event`
  // as it happens, with the same `ctx`: a state change found after each request and each
  // reply (a server added or removed between them is seen at the next: from or to
  // `unused`), each kiss-o'-death, successful request sends (`queried`) and the replies
  // taken (`replied`). Sends completed after their slot's endpoint was replaced are
  // omitted. During a callback, server(i) is the association's endpoint. `on_event` must not
  // be null. Only this form tracks the states (N bytes in its frame).
  vtr::task<full_client_end> run(on_adjust_fn on_adjust, on_event_fn on_event, void* ctx,
                                 io::cancel_token stop) {
    return loop<true>(on_adjust, on_event, ctx, stop);
  }

  [[nodiscard]] const engine<N, Interleaved>& state() const noexcept { return engine_; }
  // What a server built on this clock reports (server_status).
  [[nodiscard]] server_status status() const noexcept { return engine_.status(clock_->tai_now()); }
  // The system's and every association's state now, with their servers (snapshot.hpp).
  [[nodiscard]] sync_snapshot<endpoint, N> snapshot() const noexcept {
    sync_snapshot<endpoint, N> s;
    const instant now = clock_->tai_now();
    s.system = engine_.system(now);
    for (std::size_t i = 0; i < N; ++i) {
      s.sources[i] = engine_.source(i, now);
      if (engine_.used(i))
        s.servers[i] = ep_[i];
    }
    return s;
  }

private:
  // The per-association states last reported, and their servers (a new server in a slot
  // is reported from `unused`). In the frame of run's event form only.
  struct seen_states {
    std::array<source_state, N> state{};
    std::array<endpoint, N> server{};
  };
  struct no_seen {};

  template <bool Events>
  vtr::task<full_client_end> loop(on_adjust_fn on_adjust, on_event_fn on_event, void* ctx,
                                  io::cancel_token stop) {
    [[maybe_unused]] std::conditional_t<Events, seen_states, no_seen> seen{};
    for (;;) {
      if constexpr (Events)
        notify(seen, on_event, ctx);
      if (stop.requested())
        co_return full_client_end::canceled;
      // Send what is due.
      const time::instant now = timers_->now();
      time::instant next = time::instant::max();
      for (std::size_t i = 0; i < N; ++i) {
        if (!engine_.used(i) || engine_.refused(i))
          continue;
        if (!(now < due_[i])) {
          [[maybe_unused]] const auto before = stats_->sent;
          [[maybe_unused]] const auto queried_server = ep_[i];
          co_await send(i, stop);
          due_[i] = timers_->now() + to_duration(engine_.interval(i));
          if constexpr (Events) {
            if (stats_->sent != before && ep_[i] == queried_server)
              on_event(ctx, association_event{.what = association_event::kind::queried,
                                              .association = i});
            notify(seen, on_event, ctx);
          }
        }
        if (due_[i] < next)
          next = due_[i];
      }
      if (next == time::instant::max()) { // nothing to poll: wait for a server or stop
        next = now + time::seconds(1);
      }
      // Receive until the next one is due, or a server is added (add_server wakes it).
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), next);
      wake_ = &src.source();
      while (!src.token().requested()) {
        vtr::lease in = pool_->try_acquire();
        if (in.empty()) {
          ++stats_->no_buffer;
          co_await io::pause_until(*timers_, next, src.token());
          break;
        }
        auto c = co_await sock_->receive_from(std::move(in), src.token());
        if (!c.status) {
          if (c.status.error() != io::error::canceled) {
            ++stats_->socket_errors;
            co_await io::pause_until(*timers_, next, src.token());
          }
          break;
        }
        const instant t4 = clock_->tai_now();
        ++stats_->received;
        bool rescheduled = false;
        const handled got =
            handle(c.status->source, c.buffer.bytes(), t4, on_adjust, ctx, rescheduled);
        if constexpr (Events) {
          if (got.what == handled::reply)
            report_reply(got.association, t4, on_event, ctx);
          if (got.what == handled::kiss)
            on_event(ctx, association_event{.what = association_event::kind::kiss,
                                            .association = got.association,
                                            .from = seen.state[got.association],
                                            .to = seen.state[got.association],
                                            .kiss_code = got.kiss_code});
          notify(seen, on_event, ctx);
        }
        if (rescheduled) // `next` no longer holds
          break;
      }
      wake_ = nullptr;
    }
  }

  // Reports each association whose state differs from what `seen` holds, and records it.
  void notify(seen_states& seen, on_event_fn on_event, void* ctx) const noexcept {
    const instant now = clock_->tai_now();
    for (std::size_t i = 0; i < N; ++i) {
      const source_state to = engine_.state_of(i, now);
      source_state from = seen.state[i];
      if (to != source_state::unused && !(seen.server[i] == ep_[i]))
        from = source_state::unused; // another server in the slot
      if (to == from && seen.server[i] == ep_[i])
        continue;
      seen.state[i] = to;
      seen.server[i] = ep_[i];
      if (to != from)
        on_event(ctx, association_event{.what = association_event::kind::state,
                                        .association = i,
                                        .from = from,
                                        .to = to,
                                        .kiss_code = 0});
    }
  }

  static time::duration to_duration(double s) noexcept {
    return time::microseconds(static_cast<std::int64_t>(s * 1e6 + 0.5));
  }
  vtr::task<void> send(std::size_t i, io::cancel_token stop) {
    vtr::lease out = pool_->try_acquire();
    if (out.empty()) { // this poll is skipped: the next request counts it as a miss
      ++stats_->no_buffer;
      co_return;
    }
    // T1 is the clock read before the send, not after it completed. A software reading can
    // only be early before the send and late after it; an early T1 lengthens the measured
    // delay, as a late T2 or T4 does, so the clock filter and the sample's variance (from
    // its excess over the least delay) see it. A late T1 shortens the delay by as much as
    // it moves the offset (by half): the worst samples would look like the best. On a
    // loaded Linux host the completion of a loopback send is reaped 70 us to some hundreds
    // of us after the datagram left, often after the reply has arrived; read after it, T1
    // gave samples of near-zero delay and offsets 100 to 170 us off, which the Kalman
    // filter trusted most (the chrony comparison ended 4 to 10 ppm off). A driver or NIC
    // transmit timestamp, exact, would go to engine::transmitted.
    const auto rq = engine_.request(i, clock_->tai_now(), *leaps_);
    if (!rq)
      co_return;
    out.commit(static_cast<std::uint32_t>(encode(*rq, out.spare())));
    auto sent = co_await sock_->send_to(std::move(out), ep_[i], stop);
    if (!sent.status) {
      ++stats_->socket_errors;
      co_return;
    }
    ++stats_->sent;
  }
  // What handle() made of a datagram: nothing of ours, a reply an association took, or a
  // kiss-o'-death the engine took (with its code).
  struct handled {
    enum outcome : std::uint8_t { none, reply, kiss };
    std::size_t association = 0;
    std::uint32_t kiss_code = 0;
    outcome what = none;
  };
  // The `replied` event of `association`, with its filter's output at `t4`.
  void report_reply(std::size_t association, instant t4, on_event_fn on_event,
                    void* ctx) const noexcept {
    const source_snapshot after = engine_.source(association, t4);
    on_event(ctx, association_event{.what = association_event::kind::replied,
                                    .association = association,
                                    .has_sample = after.has_sample,
                                    .offset = after.offset,
                                    .delay = after.delay});
  }
  // Routes a datagram to its association and applies what the engine makes of it (handled).
  // `out_rescheduled` is set when the association's next request moved.
  handled handle(const endpoint& from, std::span<const std::byte> bytes, instant t4,
                 on_adjust_fn on_adjust, void* ctx, bool& out_rescheduled) noexcept {
    const auto p = decode(bytes);
    if (!p) {
      ++stats_->unknown_source;
      return {};
    }
    for (std::size_t i = 0; i < N; ++i)
      if (engine_.used(i) && ep_[i] == from && engine_.outstanding(i, p->origin)) {
        const auto out = engine_.reply(i, *p, t4, *leaps_);
        if (out.reschedule) {
          due_[i] = timers_->now() + to_duration(engine_.interval(i));
          out_rescheduled = true;
        }
        if (out.adjust && (out.adjust->what == adjustment::kind::stepped ||
                           out.adjust->what == adjustment::kind::slewed)) {
          ++stats_->adjustments;
          on_adjust(ctx, *out.adjust);
        }
        if (out.what == verdict::kiss)
          return {.association = i, .kiss_code = p->reference_id, .what = handled::kiss};
        return {.association = i, .what = handled::reply};
      }
    ++stats_->unknown_source; // not a server we asked, or not our request
    return {};
  }

  Socket* sock_;
  Timers* timers_;
  Clock* clock_;
  const leap_table* leaps_;
  buffer_pool* pool_;
  full_client_stats* stats_;
  engine<N, Interleaved> engine_;
  std::array<endpoint, N> ep_{};
  std::array<time::instant, N> due_{};
  io::cancel_source* wake_ = nullptr; // run's current receive window, while it waits
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
};

// A disciplined TAI clock over a free-running one: time = a rate map of the raw reading
// (timebase's NCO model), to which adjustments apply: a step moves it, a frequency
// correction changes its rate from the raw reading at which it is applied, continuously.
class steered_clock {
public:
  constexpr steered_clock() noexcept = default;
  constexpr explicit steered_clock(instant raw0) noexcept : map_(raw0, raw0, {}) {}

  [[nodiscard]] constexpr instant at(instant raw) const noexcept { return map_.apply(raw); }
  constexpr void apply(const adjustment& a, instant raw) noexcept {
    if (a.what != adjustment::kind::stepped && a.what != adjustment::kind::slewed)
      return;
    const timebase::fraction96 y = to_fraction(a.frequency);
    if (a.what == adjustment::kind::stepped)
      map_ = timebase::rate_map(raw, map_.apply(raw) + from_seconds(a.step), y);
    else
      map_.set_rate(raw, y);
  }
  // y (|y| < 2^-2) as a Q.96 fraction, to 2^-62.
  static constexpr timebase::fraction96 to_fraction(double y) noexcept {
    const double s = y * 0x1p62;
    const auto n = static_cast<std::int64_t>(s < 0 ? s - 0.5 : s + 0.5);
    return timebase::fraction96(n) << 34;
  }

private:
  timebase::rate_map map_{};
};

} // namespace vtr::ntp
