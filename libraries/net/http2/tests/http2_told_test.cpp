// The hooks a server connection tells a handler that has them (server.hpp, "Told"): the stream
// each call serves, before the call, and each stream's id once the flush that carried its last
// frame has handed it to the stream, not while it is still in the connection's output buffer;
// a handler without them is served as before. Over simulated streams (adapter_fixture.hpp),
// the server's stream counting the bytes its writes handed on, and the client writing its
// requests through an http2::connection and reading the server's frames raw.
#include "adapter_fixture.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The server's end of a simulated stream, counting into `*written` the bytes each write
// handed on (once that write completed).
struct counted_stream {
  // A write's awaiter that counts what the write handed on when it completes.
  template <class Inner>
  struct counted_write {
    Inner inner;
    std::uint64_t* written;
    bool await_ready() { return inner.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) { return inner.await_suspend(caller); }
    auto await_resume() {
      auto c = inner.await_resume();
      if (c.status)
        *written += *c.status;
      return c;
    }
  };
  sim::legacy::stream end;
  std::uint64_t* written;

  auto read(lease bytes, io::cancel_token t) { return end.read(std::move(bytes), t); }
  auto write(lease bytes, io::cancel_token t) {
    // Built in place: the inner awaiter neither moves nor copies.
    return counted_write<decltype(end.write(std::move(bytes), t))>{end.write(std::move(bytes), t),
                                                                   written};
  }
  auto write(lease bytes, io::cancel_token t, io::write_option o) {
    return counted_write<decltype(end.write(std::move(bytes), t, o))>{
        end.write(std::move(bytes), t, o), written};
  }
  auto shutdown_write() { return end.shutdown_write(); }
  void close() { end.close(); }
};

// What a told handler saw: per call, its path and the stream it was told; per response
// written, its stream and the bytes the server's stream had handed on by then.
struct told_log {
  std::uint64_t written = 0; // counted_stream's count
  std::vector<std::string> calls;
  std::vector<std::uint32_t> written_streams;
  std::vector<std::uint64_t> written_at;
};

// Answers "/" with "ok" and anything else with 32 KiB, and records the hooks into `*log`.
struct told {
  told_log* log = nullptr;
  std::uint32_t stream = 0;
  void operator()(const http::request& rq, http2::response& rs) {
    log->calls.push_back(std::string(rq.head.target) + "#" + std::to_string(stream));
    if (rq.head.target == "/")
      rs.write("ok");
    else
      rs.write(std::string(32768, 'x'));
  }
  void stream_started(std::uint32_t id) noexcept { stream = id; }
  void response_written(std::uint32_t id) noexcept {
    log->written_streams.push_back(id);
    log->written_at.push_back(log->written);
  }
};

// GETs of `paths`, sent at once; records into `ends` the octet offset in the server's
// stream just past each stream's END_STREAM frame (indexed by stream id / 2), until every
// stream has ended or the stream closes.
task<void> gets(raw_peer& p, std::vector<std::string> paths, io::cancel_token stop,
                std::vector<std::uint64_t>* ends) {
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  for (const std::string& path : paths) {
    const http::field pseudo[] = {
        {":method", "GET"}, {":scheme", "https"}, {":path", path}, {":authority", "a.test"}};
    std::uint32_t id = 0;
    auto w = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
    REQUIRE(w.has_value());
    p.used += *w;
  }
  ends->assign(paths.size(), 0);
  std::size_t ended = 0;
  std::uint64_t offset = 0;
  if (!co_await flush(p))
    co_return;
  while (ended < paths.size()) {
    if (!co_await read_some(p, stop))
      break;
    while (p.have >= http2::frame_header_size) {
      const http2::frame_header h = http2::read_frame_header(p.in.data());
      const std::size_t size = http2::frame_header_size + h.length;
      if (p.have < size)
        break;
      offset += size;
      const bool data_or_head =
          h.type == http2::frame_type::data || h.type == http2::frame_type::headers;
      if (h.stream != 0 && data_or_head && (h.flags & http2::flags::end_stream) &&
          h.stream / 2 < ends->size()) {
        (*ends)[h.stream / 2] = offset;
        ++ended;
      }
      p.take(size); // 32 KiB fits the default windows: no WINDOW_UPDATE owed
    }
  }
}

// Each of `streams` told once: `early` of them before the last END_STREAM was handed on
// (a flush early), each of the others once its own was.
void check_told_once_each(const told_log& log, const std::vector<std::uint64_t>& ends,
                          std::size_t streams, std::size_t early) {
  std::vector<bool> told(streams, false);
  std::size_t before = 0;
  for (std::size_t i = 0; i < streams; ++i) {
    const std::uint32_t id = log.written_streams[i];
    REQUIRE(id % 2 == 1 && id / 2 < streams);
    CHECK(!told[id / 2]);
    told[id / 2] = true;
    if (log.written_at[i] < ends[streams - 1])
      ++before;
    else
      CHECK(log.written_at[i] >= ends[id / 2]);
  }
  CHECK_EQ(before, early);
}

} // namespace

TEST_CASE("h2 told: each call is told its stream first, and each stream is told written after "
          "the flush that carried its END_STREAM") {
  fixture_t<told, 8192> f; // an output buffer of 8 KiB: /big takes several flushes
  told_log log;
  f.h.log = &log;
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(counted_stream{std::move(server), &log.written}, f.ex,
                                     f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats,
                                     f.stop.token()));
  raw_peer p(client, http2::role::client);
  std::vector<std::uint64_t> ends;
  REQUIRE(f.run(gets(p, {"/", "/big"}, f.stop.token(), &ends), seconds(30)));
  REQUIRE(log.calls.size() == 2u);
  CHECK_EQ(log.calls[0], "/#1");
  CHECK_EQ(log.calls[1], "/big#3");
  REQUIRE(log.written_streams.size() == 2u);
  CHECK_EQ(log.written_streams[0], 1u);
  CHECK_EQ(log.written_streams[1], 3u);
  REQUIRE(ends.size() == 2u);
  // Told once the bytes through each END_STREAM were handed to the stream, not before.
  CHECK(log.written_at[0] >= ends[0]);
  CHECK(log.written_at[1] >= ends[1]);
  // /'s end went in the first flush, /big's several flushes later: told at its own.
  CHECK(log.written_at[0] < ends[1]);
}

TEST_CASE("h2 told: twenty streams ended before one flush are each told after it, none early") {
  fixture_t<told, 8192> f;
  told_log log;
  f.h.log = &log;
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(counted_stream{std::move(server), &log.written}, f.ex,
                                     f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats,
                                     f.stop.token()));
  raw_peer p(client, http2::role::client);
  constexpr std::size_t streams = 20;
  const std::vector<std::string> paths(streams, "/");
  std::vector<std::uint64_t> ends;
  REQUIRE(f.run(gets(p, paths, f.stop.token(), &ends), seconds(30)));
  // Each stream is answered (the fixture's six response buffers serve the first six; the
  // others are answered 503 at once) and ends before the flush.
  CHECK_EQ(f.sstats.refused_no_slot, 0u);
  CHECK_EQ(f.sstats.requests, streams);
  REQUIRE(log.written_streams.size() == streams);
  REQUIRE(ends.size() == streams);
  // More streams were held for one flush than the eight a fixed table would keep: every
  // response went in the first flush, so each of them waited for it.
  CHECK(ends[streams - 1] <= log.written_at[0]);
  // Told in the order their slots ended (the 503s first), each once, after its END_STREAM.
  check_told_once_each(log, ends, streams, 0);
}

TEST_CASE("h2 told: when the memory refuses a larger table, a stream past the held is told at "
          "once and those held after the flush, each once") {
  fixture_t<told, 8192> f;
  told_log log;
  f.h.log = &log;
  // The connection's memory, refusing the table's growth past its first eight ids alone.
  alloc::arena_memory memory;
  memory.take = [](void* /*ctx*/, std::size_t bytes, std::size_t align) noexcept -> void* {
    return bytes == 16 * sizeof(std::uint32_t) ? nullptr
                                               : alloc::default_take(nullptr, bytes, align);
  };
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(counted_stream{std::move(server), &log.written}, f.ex,
                                     f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats,
                                     f.stop.token(), memory));
  raw_peer p(client, http2::role::client);
  constexpr std::size_t streams = 20;
  const std::vector<std::string> paths(streams, "/");
  std::vector<std::uint64_t> ends;
  REQUIRE(f.run(gets(p, paths, f.stop.token(), &ends), seconds(30)));
  CHECK_EQ(f.sstats.requests, streams);
  REQUIRE(log.written_streams.size() == streams);
  REQUIRE(ends.size() == streams);
  // Twelve found no room (the table refused to grow past eight) and were told before the
  // flush; the eight held, after it.
  check_told_once_each(log, ends, streams, streams - 8);
}
