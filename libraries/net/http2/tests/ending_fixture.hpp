// A connection served with the two signals of its end (server_connection::run(ending, cut)), and
// the raw client on it. For http2_ending_test.cpp and http2_rooms_ends_test.cpp.
#pragma once

#include "pumped_peer.hpp"
#include <cstddef>
#include <utility>
#include <vtr/arena/arena.hpp>

namespace http2_twin {

template <class H, std::size_t ConnBuffer = 16384>
struct ending_fixture : stream_fixture<H, ConnBuffer> {
  io::cancel_source ending, cut;
  bool over = false; // run() has returned

  // Puts the raw client on a served connection; it offers the windows of `offers`.
  void connect_apart(http2::config offers = {}) {
    auto [ours, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(serve_apart(std::move(server), *this));
    this->client.emplace(std::move(ours));
    this->peer.emplace(*this->client, http2::role::client, offers);
    this->st.peer = &*this->peer;
  }
  static task<void> serve_apart(sim::legacy::stream s, ending_fixture& f) {
    alloc::arena_memory memory{};
    http2::server_connection<sim::legacy::stream, exec::executor, H> c(
        s, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, memory);
    co_await c.run(f.ending.token(), f.cut.token());
    f.over = true;
  }
  static task<void> sleep(exec::executor& ex, duration d) { (void)co_await ex.sleep_for(d); }
  void pass(duration d) { REQUIRE(this->run(sleep(this->ex, d))); }

  ~ending_fixture() { // before the two sources go
    ending.request_cancel();
    cut.request_cancel();
    this->pump_stop.request_cancel();
    this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(60));
  }
};

} // namespace http2_twin
