// A served connection (adapter_fixture.hpp) with a raw client on it that sends and reads by
// itself: a test opens streams and looks at what came back on each. The bodies it sends go as
// the windows allow.
#pragma once

#include "adapter_fixture.hpp"
#include "holding_stream.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace http2_twin {

// The body byte at offset `i`: a pattern a reader checks, so a lost or repeated piece shows.
inline std::byte pattern(std::uint64_t i) {
  return static_cast<std::byte>((i * 7 + i / 251) & 0xff);
}

// One stream of the raw client: its request body to send, and what came back.
struct peer_stream {
  std::uint32_t id = 0;
  std::uint64_t size = 0, sent = 0;          // the body's length, and the bytes sent so far
  std::uint64_t stop_at = ~std::uint64_t{0}; // send no more than this (a body cut off)
  bool end_sent = false;
  std::uint16_t status = 0;
  std::string got;
  http2::error_code code{};
  bool ended = false, reset = false;
  int order = 0;                  // when it ended, counted from 1 over the connection's streams
  std::string length;             // the response's content-length, when it had one
  std::string fields;             // the response's other fields, each "name: value\n"
  std::string trailers;           // its trailer fields, each "name: value\n"
  int frames = 0;                 // DATA frames received
  int heads = 0;                  // HEADERS frames (sections) received, trailers included
  bool ended_by_trailers = false; // END_STREAM came on the trailer section
};

// The raw client's side: its streams, and the cancel that makes it write what the test
// queued since its last read.
struct pump_state {
  raw_peer* peer;
  std::deque<peer_stream> streams;
  io::cancel_source* poke = nullptr;
  int ended = 0;
  std::vector<std::uint32_t> last_numbers; // of each GOAWAY that came: its last stream
  bool closed = false;
  bool keeps_shut = false; // set by a test: no window opens again
  void wake() {
    if (poke != nullptr)
      poke->request_cancel();
  }
};

// Opens a stream: `method` `path`, with a body of `size` pattern() bytes sent as the
// windows allow (none: END_STREAM on the HEADERS), declaring content-length when `declare`.
inline peer_stream& open(pump_state& st, std::string_view method, std::string_view path,
                         std::uint64_t size, bool declare = false) {
  raw_peer& p = *st.peer;
  const http::field pseudo[] = {
      {":method", method}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  const std::string length = std::to_string(size);
  const http::field fields[] = {{"content-length", length}};
  std::uint32_t id = 0;
  const std::span<const http::field> declared(fields, declare ? 1u : 0u);
  auto w = p.c.write_request({pseudo, {}, declared}, size == 0, p.spare(), id);
  CHECK(w.has_value());
  p.used += w.value_or(0);
  peer_stream& s = st.streams.emplace_back();
  s.id = id;
  s.size = size;
  s.end_sent = size == 0;
  st.wake();
  return s;
}

inline void write_some(pump_state& st) {
  raw_peer& p = *st.peer;
  std::vector<std::byte> piece;
  for (auto& s : st.streams) {
    if (s.end_sent || s.reset || s.ended)
      continue;
    const std::uint64_t limit = std::min(s.size, s.stop_at);
    if (s.sent >= limit)
      continue;
    piece.resize(std::min<std::uint64_t>(limit - s.sent, 16384));
    for (std::size_t i = 0; i < piece.size(); ++i)
      piece[i] = pattern(s.sent + i);
    const bool last = s.sent + piece.size() == s.size;
    const http2::data_written w = p.c.write_data(s.id, piece, last, p.spare());
    p.used += w.written;
    s.sent += w.taken;
    if (w.ended)
      s.end_sent = true;
  }
}

// Writes DATA for every stream while its window, the connection's and the output allow.
inline void write_bodies(pump_state& st) {
  for (std::size_t before = st.peer->used + 1; st.peer->used != before;) {
    before = st.peer->used;
    write_some(st);
  }
}

// Records a response's HEADERS in `s`.
inline void note_head(peer_stream& s, const http2::event& ev) {
  s.status = ev.status;
  for (const http::field& field : ev.fields) {
    if (field.name == "content-length")
      s.length = std::string(field.value);
    else
      s.fields += std::string(field.name) + ": " + std::string(field.value) + "\n";
  }
}

// A HEADERS section: the response's head, or its trailers.
inline void note_section(peer_stream& s, const http2::event& ev) {
  ++s.heads;
  if (!ev.trailers) {
    note_head(s, ev);
    return;
  }
  for (const http::field& field : ev.fields)
    s.trailers += std::string(field.name) + ": " + std::string(field.value) + "\n";
  s.ended_by_trailers = ev.end_stream;
}

inline void take_events(pump_state& st) {
  raw_peer& p = *st.peer;
  for (;;) {
    const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
    if (r.ev.kind == http2::event_kind::none) {
      p.take(r.consumed);
      return;
    }
    if (r.ev.kind == http2::event_kind::goaway)
      st.last_numbers.push_back(r.ev.last_stream);
    for (auto& s : st.streams) {
      if (s.id != r.ev.stream || s.ended)
        continue;
      if (r.ev.kind == http2::event_kind::headers)
        note_section(s, r.ev);
      if (r.ev.kind == http2::event_kind::data) {
        ++s.frames;
        s.got.append(reinterpret_cast<const char*>(r.ev.data.data()), r.ev.data.size());
        if (!st.keeps_shut)
          p.c.consume(s.id, r.ev.data.size());
      }
      if (r.ev.kind == http2::event_kind::reset || r.ev.kind == http2::event_kind::stream_error) {
        s.reset = true;
        s.code = r.ev.code;
      }
      if (r.ev.end_stream || s.reset) {
        s.ended = true;
        s.order = ++st.ended;
      }
    }
    p.take(r.consumed);
  }
}

// Runs the raw client until `stop`: sends what the windows allow, reads, answers.
inline task<void> pump(pump_state& st, io::cancel_token stop) {
  raw_peer& p = *st.peer;
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  while (!stop.requested()) {
    write_bodies(st);
    if (!co_await flush(p))
      break;
    io::linked_cancel_source poke(stop);
    st.poke = &poke.source();
    const bool more = co_await read_some(p, poke.token());
    st.poke = nullptr;
    if (!more) {
      if (poke.source().requested() && !stop.requested())
        continue; // poked: the test queued frames
      break;
    }
    take_events(st);
  }
  st.closed = true;
}

// A served connection with the raw client on it (`st`, `p`), torn down before its members:
// the pump and the server's tasks end in the destructor's body.
template <class H, std::size_t ConnBuffer = 16384, std::size_t Responses = 6>
struct stream_fixture : fixture_t<H, ConnBuffer, Responses> {
  stream_fixture() {
    this->h.ex = &this->ex;
    this->scfg.limits.max_body = 2 << 20;
  }
  stream_fixture(const stream_fixture&) = delete;
  std::optional<sim::legacy::stream> client; // the client's end of the served connection
  std::optional<raw_peer> peer;
  pump_state st;
  io::cancel_source pump_stop;
  // The connection's arena memory when set before connect() (else the server's own).
  alloc::arena_memory* memory = nullptr;
  // Set before connect(): the server writes to a holding_stream, which notes it in `layer`.
  bool holds = false;
  layer_log layer;
  // Serves a connection (with scfg as the test set it) and puts the raw client on it.
  raw_peer& connect() {
    if (holds) {
      layer.clock = &this->w;
      auto [ours, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
      this->ex.spawn(http2::serve_connection(holding_stream(std::move(server), layer), this->ex,
                                             this->conn_pool, this->resp_pool, this->h, this->scfg,
                                             this->sstats, this->stop.token()));
      client.emplace(std::move(ours));
    } else if (memory != nullptr) {
      auto [ours, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
      this->ex.spawn(http2::serve_connection(std::move(server), this->ex, this->conn_pool,
                                             this->resp_pool, this->h, this->scfg, this->sstats,
                                             this->stop.token(), *memory));
      client.emplace(std::move(ours));
    } else {
      client.emplace(this->serve());
    }
    peer.emplace(*client, http2::role::client);
    st.peer = &*peer;
    return *peer;
  }
  // Starts the raw client's pump, connecting first if the test has not.
  raw_peer& start() {
    if (!peer)
      connect();
    this->ex.spawn(pump(st, pump_stop.token()));
    return *peer;
  }
  bool until(auto&& done, duration limit = seconds(10)) { return this->run_until(done, limit); }
  ~stream_fixture() {
    pump_stop.request_cancel();
    this->stop.request_cancel();
    this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(60));
  }
};

inline std::string text(const peer_stream& s) { return s.got; }

} // namespace http2_twin
