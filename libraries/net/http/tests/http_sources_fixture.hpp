// The server over simulated streams that carry the sources of their buffers, for
// http_sources_test: pools that run out and recover (fixed ones by a held lease, paged ones
// by a refusing allocator), sources that can fail or be late, and client sessions that
// record what came back and when.
#pragma once

#include "http_fixture.hpp"
#include <list>
#include <string>
#include <vector>
#include <vtr/http/source_stream.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
using signal_type = io::buffer_release_signal<queue_type>;
using notify_type = io::testing::release_publication<signal_type>;

// A pool over caller storage, exhausted by leasing everything it has left; giving that
// back publishes the recovery.
template <std::uint32_t Size, std::uint32_t Count>
struct fixed_storage {
  explicit fixed_storage(notify_type notify) : pool(notify) {}
  notifying_fixed_buffer_pool<Size, Count, notify_type> pool;
  std::vector<lease> held;
  void exhaust() {
    while (pool.available() != 0)
      held.push_back(pool.try_acquire());
  }
  void recover() { held.clear(); }
  // Tries that found nothing.
  [[nodiscard]] std::size_t failed_tries() const { return pool.stats().acquire_failures; }
};

// A pool over an allocator that refuses every slab until it recovers, with no lease alive
// whose release would say so.
template <std::uint32_t Size>
struct paged_storage {
  explicit paged_storage(notify_type notify)
      : pool(Size, notify, alloc::allocator_ref<sim::faulty_allocator<>>(memory)) {}
  sim::faulty_allocator<> memory{19};
  notifying_paged_buffer_pool<notify_type, alloc::allocator_ref<sim::faulty_allocator<>>> pool;
  void exhaust() { memory.fail_after = 0; }
  void recover() {
    memory.recover();
    pool.notify_recovery();
  }
  [[nodiscard]] std::size_t failed_tries() const { return memory.refusals(); }
};

enum class trouble : std::uint8_t { none, out_of_space, io_failure, invalid };

// A source whose acquire may throw, or give its buffer `delay` later: under the token, or
// `deaf` to it.
template <class Inner>
struct troubled_source {
  Inner* inner;
  exec::executor* timers;
  trouble failure = trouble::none;
  duration delay{};
  bool deaf = false;
  int acquires = 0;
  [[nodiscard]] auto& provider() const noexcept { return inner->provider(); }
  task<io::outcome<lease>> acquire(std::uint32_t headroom, io::cancel_token token) {
    ++acquires;
    if (failure == trouble::out_of_space)
      raise<vtr::out_of_space>(errc::no_space);
    if (failure == trouble::io_failure)
      raise<vtr::io_failure>(errc::io_failure);
    if (failure == trouble::invalid)
      raise<vtr::invalid_argument>(errc::invalid_argument);
    if (delay.ns != 0)
      (void)co_await timers->sleep_for(delay, deaf ? io::cancel_token{} : token);
    co_return co_await inner->acquire(headroom, deaf ? io::cancel_token{} : token);
  }
};

// One client's connection: what it read, and when its stream ended.
struct session {
  sim::legacy::stream client;
  std::string reply;
  bool ended = false;
  instant ended_at{};
  io::cancel_source stop; // this connection's alone; the server's is the world's
};

// A world with a request and a response source. Its connections and clients are stopped
// and drained before anything they use goes.
template <class Handler, class Requests, class Responses>
struct source_lab {
  using request_inner = io::waitable_buffer_source<decltype(Requests::pool), queue_type>;
  using response_inner = io::waitable_buffer_source<decltype(Responses::pool), queue_type>;

  fixture_t<Handler> world;
  queue_type queue{&world.ex};
  signal_type signal{queue};
  Requests requests{notify_type{&signal}};
  Responses responses{notify_type{&signal}};
  request_inner request_waits{requests.pool, signal};
  response_inner response_waits{responses.pool, signal};
  troubled_source<request_inner> request_source{&request_waits, &world.ex};
  troubled_source<response_inner> response_source{&response_waits, &world.ex};
  std::list<session> sessions;
  io::cancel_source quit; // ends the clients
  instant began = world.w.now();

  ~source_lab() {
    world.stop.request_cancel();
    for (session& each : sessions)
      each.stop.request_cancel();
    quit.request_cancel();
    VTR_ASSERT(world.run_until([this] { return world.ex.stats().live_tasks == 0; }, seconds(200)));
  }

  // Connects a client, which sends `text` (when there is any) and reads to the end.
  session& open(std::string_view text) { return open(text, world.stop.token()); }
  session& open(std::string_view text, io::cancel_token stop) {
    auto [client, server] = sim::legacy::make_stream_pair(world.b);
    session& made = sessions.emplace_back(std::move(client));
    world.ex.spawn(http::serve_connection_sources(
        http::source_stream(std::move(server), request_source, response_source), world.ex, world.h,
        world.cfg, world.stats, stop));
    if (!text.empty())
      say(made, text);
    world.ex.spawn(collect(this, &made));
    return made;
  }
  void say(session& to, std::string_view text) {
    world.ex.spawn(send_text(to.client, world.client_pool.try_acquire(), text));
  }
  static task<void> collect(source_lab* lab, session* into) {
    for (;;) {
      auto got =
          co_await into->client.read(lab->world.client_pool.try_acquire(), lab->quit.token());
      if (!got.status || *got.status == 0)
        break;
      into->reply.append(reinterpret_cast<const char*>(got.buffer.bytes().data()),
                         got.buffer.size());
    }
    into->ended_at = lab->world.w.now();
    into->ended = true;
  }

  static task<void> rest(exec::executor* timers, duration span) {
    co_await timers->sleep_for(span);
  }
  void pass(duration span) { REQUIRE(world.run(rest(&world.ex, span))); }
  [[nodiscard]] bool ends(const session& watched, duration limit = seconds(120)) {
    return world.run_until([&] { return watched.ended; }, limit);
  }
  // Whole seconds from the lab's start to the end of a session, to compare with a deadline.
  [[nodiscard]] std::int64_t ended_after(const session& watched) const {
    return (watched.ended_at - began).ns / 1'000'000'000;
  }
  // Every buffer of both pools comes back within the lingering close's time (the client
  // sees the end of the stream before the server's side is done).
  [[nodiscard]] bool storage_back() {
    return world.run_until(
        [this] {
          return requests.pool.stats().live_bytes == 0 && responses.pool.stats().live_bytes == 0;
        },
        seconds(2));
  }
};

constexpr std::string_view get_close =
    "GET /a HTTP/1.1\r\nHost: example\r\nConnection: close\r\n\r\n";
constexpr std::string_view get_keep = "GET /k HTTP/1.1\r\nHost: example\r\n\r\n";
constexpr std::string_view ok_line = "HTTP/1.1 200 OK\r\n";
} // namespace
