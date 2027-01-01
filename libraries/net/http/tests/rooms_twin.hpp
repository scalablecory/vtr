// HTTP/1.1 for http's suite of ends (vtr/http/testing/room_ends.hpp), and for the cases of rooms
// that HTTP/1.1 alone has: a served handler with a client that opens a connection for each
// request, over simulated streams with a virtual clock. The client reads `takes` bytes, and the
// server hears of it `latency` later.
#pragma once

#include "answer_bytes.hpp"
#include "http_fixture.hpp"
#include <algorithm>
#include <cstdint>
#include <list>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/http/testing/room_ends.hpp>

namespace {

namespace ends = vtr::http::testing::room_ends;

// An answer with the client's end of its connection.
struct wire_answer : answer_bytes {
  sim::legacy::stream client;
  io::cancel_source stop_reading;
};

// A streaming handler as a mixed one, whose client is watched while it runs (mixed_handler).
template <class Site>
struct watched : Site {
  bool streams(const http::request_head&) const noexcept { return true; }
  task<void> operator()(const http::request&, http::response&) { co_return; }
};
template <class Site>
  requires http::mixed_handler<Site>
struct watched<Site> : Site {};

// HTTP/1.1 for the suites. `Watched`: with a watch on the client while a handler runs, without
// which the server hears that it left from a write alone. `Size`: bytes of the response pool's
// buffers. `Times`: how much more the client takes than the suite says, whose few bytes are of a
// body alone, where here they are of the head and the chunks' lines too.
template <std::size_t Size, std::uint32_t Times = 1, bool Watched = false>
struct over_http1_of {
  using timers = exec::executor;
  struct refusal {
    refused_frames::refuse_nth next{1};
  };
  static constexpr std::size_t buffer = Size;

  template <class Site>
  struct twin : fixture_t<std::conditional_t<Watched, watched<Site>, Site>, Size> {
    using base = fixture_t<std::conditional_t<Watched, watched<Site>, Site>, Size>;
    explicit twin(const ends::options& of)
        : takes(of.takes * Times), latency(of.latency), memory(of.memory) {
      if constexpr (requires { this->h.ex; })
        this->h.ex = &this->ex;
      if constexpr (requires { this->h.pool; })
        this->h.pool = &this->resp_pool;
      pipe.latency = of.latency;
      pipe.capacity = of.transport != 0 ? of.transport : takes == 0 ? 1000 : takes;
      this->cfg.write_timeout = of.write_timeout;
    }
    ~twin() {
      base::stop.request_cancel();
      for (wire_answer& each : all) {
        each.stop_reading.request_cancel();
        each.client.close();
      }
      (void)this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(120));
    }
    std::uint32_t takes;
    duration latency;
    alloc::arena_memory* memory; // of every connection's arenas, when not null
    sim::stream_config pipe;
    std::list<wire_answer> all;

    // Opens a connection and sends `text` on it: one request, or several.
    wire_answer& send(std::string text, bool head = false) {
      auto [client, server] = sim::legacy::make_stream_pair(this->b, pipe);
      wire_answer& one = all.emplace_back();
      one.client = std::move(client);
      one.head = head;
      this->ex.spawn(serves(std::move(server)));
      this->ex.spawn(reads(one));
      this->ex.spawn(writes(one, std::move(text)));
      return one;
    }
    // The same client sends more.
    void also(wire_answer& one, std::string text) { this->ex.spawn(writes(one, std::move(text))); }
    wire_answer& ask(const char* path, const char* method = "GET") {
      return send(std::string(method) + " " + path + " HTTP/1.1\r\nHost: a\r\n\r\n",
                  std::string_view(method) == "HEAD");
    }
    template <class Done>
    bool until(Done&& done, duration limit = seconds(10)) {
      return this->run_until(done, limit);
    }
    void pass(duration time) {
      const instant end = now() + time;
      this->ex.spawn(sleep(this->ex, time));
      (void)until([&] { return now() >= end; }, time + seconds(1));
    }
    instant now() { return this->w.now(); }
    void stop() { base::stop.request_cancel(); }
    void takes_back(wire_answer& one) {
      one.stop_reading.request_cancel();
      one.client.close();
      one.ended = true;
    }
    void stops_reading() {
      for (wire_answer& each : all)
        each.stop_reading.request_cancel();
    }
    void hangs_up() {
      for (wire_answer& each : all)
        each.client.close();
    }
    bool closed() const {
      return std::ranges::any_of(all, [](const wire_answer& each) { return each.closed; });
    }
    std::uint32_t held() { return this->resp_pool.in_use(); }
    std::uint32_t connections() { return serving; }
    // One connection's task.
    task<void> serves(sim::legacy::stream server) {
      ++serving;
      alloc::arena_memory own{};
      try {
        co_await http::serve_connection(std::move(server), this->ex, this->conn_pool,
                                        this->resp_pool, this->h, this->cfg, this->stats,
                                        base::stop.token(), vtr::default_frames,
                                        memory != nullptr ? *memory : own);
      } catch (const vtr::out_of_space&) { // a refused frame, which serve() counts
        ++this->stats.frame_refusals;
      }
      --serving;
    }

  private:
    std::uint32_t serving = 0;
    static task<void> sleep(exec::executor& on, duration time) {
      (void)co_await on.sleep_for(time);
    }
    task<void> writes(wire_answer& to, std::string text) {
      for (std::size_t at = 0; at < text.size(); at += 4096)
        co_await send_text(to.client, this->client_pool.try_acquire(),
                           std::string_view(text).substr(at, 4096));
    }
    task<void> reads(wire_answer& one) {
      if (takes == 0)
        co_return;
      while (!one.stop_reading.token().requested()) {
        auto c =
            co_await one.client.read(this->client_pool.try_acquire(), one.stop_reading.token());
        if (!c.status && c.status.error() == io::error::canceled)
          co_return;
        one.broken = !c.status.has_value();
        one.closed = one.broken || *c.status == 0;
        one.raw.append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
        one.look();
        if (one.closed)
          co_return;
        if (takes < 65535)
          (void)co_await this->ex.sleep_for(latency); // the server hears of it then
      }
    }
  };
};
using over_http1 = over_http1_of<65536>;
using over_http1_watched = over_http1_of<65536, 1, true>;

} // namespace
