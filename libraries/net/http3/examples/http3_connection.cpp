// HTTP/3 driven from a loop of your own, with no executor and no coroutine: a
// server_connection over one QUIC connection, handed each QUIC event and polled for
// requests, answering one at once and one in steps as QUIC takes the bytes. QUIC runs here
// over its test harness's in-memory link, the client is this library's test client. In a
// real program the connection is one that a quic::endpoint accepted from a socket: one
// server_connection is made for each connection the endpoint accepts (before its handshake
// completes, or at once after), destroyed at its `closed` event before the endpoint gives
// the slot to another client, and the loop runs QUIC's timers too, as the harness does.
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <vtr/http3/connection.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/quic/testing/harness.hpp>

namespace http3 = vtr::http3;

namespace {

std::span<const std::byte> bytes(std::string_view text) {
  return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

// guide: steps
// A response in steps: its head, then the numbers 0 to 99999, one per line, a hundred lines
// to a DATA frame, written while the stream's queue has room; then the end. Called each
// turn until `done`.
struct counting {
  static constexpr int last = 100'000;
  static constexpr std::size_t room = 16384; // a piece is queued while less than this waits
  vtr::quic::stream_id stream = 0;
  bool asked = false;     // `stream` holds a request to answer
  int next = -1;          // the next number; -1: the head has not gone
  bool done = false;      // ended, or given up
  std::size_t queued = 0; // the most that waited in the queue

  void step(http3::server_connection& h3) {
    if (next < 0) {
      const vtr::http::field fields[] = {{"content-type", "text/plain"}};
      if (!h3.respond_head(stream, 200, fields)) { // reset, closed, or no memory
        h3.abandon(stream);
        done = true;
        return;
      }
      next = 0;
    }
    while (next < last && h3.pending_output(stream) < room) {
      char piece[100 * 7]; // a hundred numbers of up to five digits, each with its newline
      std::size_t size = 0;
      for (const int end = next + 100; next < end; ++next)
        size += static_cast<std::size_t>(
            std::snprintf(piece + size, sizeof piece - size, "%d\n", next));
      if (!h3.respond_data(stream, bytes({piece, size}), next == last)) {
        h3.release(stream); // not ended: the stream is reset, the request let go
        done = true;
        return;
      }
      queued = std::max(queued, h3.pending_output(stream));
    }
    if (next == last) {
      h3.release(stream); // the response goes on leaving
      done = true;
    }
  }
};
// guide: end

} // namespace

int main() {
  namespace qt = vtr::quic::testing;
  qt::harness link;
  vtr::alloc::page_supply memory; // the heap: QPACK's tables, streams, each request's arena
  http3::server_connection h3(link.server, memory);
  http3::testing::client client;
  for (const char* path : {"/", "/count"}) {
    http3::testing::exchange get;
    get.path = path;
    client.requests.push_back(std::move(get));
  }

  if (!link.start()) // the client's first flight
    return 1;
  // guide: loop
  counting count;
  const bool finished = link.run_until([&] {
    // The server's side of one turn: QUIC's events in, requests out, answers back.
    vtr::quic::event e;
    while (link.server.poll_event(e))
      h3.on_quic_event(e);
    http3::event ev;
    while (h3.poll(ev)) {
      if (ev.kind == http3::event_kind::reset) { // the client reset a request still ours
        h3.release(ev.stream);
        if (count.asked && ev.stream == count.stream)
          count.done = true;
        continue;
      }
      if (ev.kind != http3::event_kind::request)
        continue; // closed: nothing more comes
      const vtr::http::request_head& head = *h3.request_head(ev.stream);
      std::printf("%.*s %.*s\n", static_cast<int>(head.method.size()), head.method.data(),
                  static_cast<int>(head.target.size()), head.target.data());
      const vtr::http::field fields[] = {{"content-type", "text/plain"}};
      bool answered = false;
      if (head.target == "/count" && !count.asked) {
        count.stream = ev.stream;
        count.asked = answered = true;      // answered in steps, below
      } else if (head.target == "/count") { // one count at a time
        answered = h3.respond(ev.stream, 503, fields, bytes("counting already\n"));
      } else {
        answered = h3.respond(ev.stream, 200, fields, bytes("hello over HTTP/3\n"));
      }
      if (!answered) { // the connection closed, or the heap refused: the request is still ours
        std::puts("  not answered");
        h3.release(ev.stream);
      }
    }
    if (count.asked && !count.done)
      count.step(h3);
    client(link.client); // the client's turn
    return client.all_done();
  });
  // guide: end

  for (const http3::testing::exchange& x : client.requests)
    std::printf("%s: %u, %zu bytes in %zu DATA frames\n", x.path.c_str(), x.status,
                x.response_body.size(), x.data_frames);
  std::printf("the most /count left waiting for QUIC: %zu octets\n", count.queued);
  std::printf("requests %llu, responses %llu\n",
              static_cast<unsigned long long>(h3.statistics().requests),
              static_cast<unsigned long long>(h3.statistics().responses));
  return finished ? 0 : 1;
}
