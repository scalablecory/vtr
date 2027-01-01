// HTTP server limits, protocol deadlines and admission policy, and the server's counters
// (server_stats). Configuration must outlive each server and connection using it and remain
// unchanged while they run.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>

namespace vtr::http {

// For server_config::max_requests_per_connection: as many as the client sends.
inline constexpr std::uint32_t no_limit = ~std::uint32_t{0};

// Per-server resource and protocol bounds, validated before admitting connections.
struct server_config {
  http::limits limits{};
  time::duration idle_timeout = time::seconds(30); // waiting for a request's first byte
  time::duration head_timeout = time::seconds(10); // first byte to end of head
  time::duration body_timeout = time::seconds(30); // end of head to end of body
  // One response (one write when streaming). After the server's stop, all that a connection still
  // sends has one write_timeout together, from the stop, or from its first send when that comes
  // later; a send that the stop finds under way keeps its own.
  time::duration write_timeout = time::seconds(30);
  time::duration linger = time::seconds(1); // draining input before close
  // Ends what a stopped server still sends and drains, at once: for a program that doesn't wait
  // for write_timeout at its end. Requested at the stop or after it: alone it wakes no connection
  // that waits for a request, and no handler. Unset, nothing is cut.
  io::cancel_token cut{};
  // The answer to the last one says Connection: close, and the client opens another
  // connection: for who has a reason to, such as clients that move to a new server.
  std::uint32_t max_requests_per_connection = no_limit;
  std::string_view server_name = "vtr";
  // After an accept that failed for want of memory (or of descriptors with no connection of
  // the server's to end), the accept loop waits this long before trying again: a failure
  // is not a reason to spin (io::accept_gate). With connections open, no descriptor free
  // waits for one of them to end instead.
  time::duration accept_backoff = time::milliseconds(100);
  // A connection over max_connections gets a 503 before it is closed. The write is done
  // by the accept loop itself, so it is bounded by this (it normally completes at once:
  // a new connection's send buffer is empty).
  time::duration reject_timeout = time::milliseconds(100);
  // Rejected connections that may close gracefully at once, each in a task of its own
  // (one frame from serve's `frames` and one timer): it writes the 503, shuts down writing
  // and discards input for up to `reject_timeout` + `linger`, so a request already received
  // does not turn the close into a reset (RFC 9293 3.10.4) that the client may see
  // instead of the 503. With 0, or while that many linger, the accept loop writes the
  // 503 itself and closes at once (the hazard in the README). Size `frames` and the
  // timer heap for max_connections + this.
  unsigned lingering_rejections = 0;

  // Refuses limits with no head budget; a timeout, the accept backoff (0 would spin on a
  // failing accept) or the reject timeout that is not positive; a negative linger; no
  // requests per connection; a server name that is not a valid field value (CR, LF or NUL
  // would inject a field). serve() returns at once, and a connection closes its stream at
  // once (counted in invalid_config), when the config is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const time::duration zero{};
    return limits.max_head > 0 && idle_timeout > zero && head_timeout > zero &&
           body_timeout > zero && write_timeout > zero && linger >= zero &&
           max_requests_per_connection > 0 && detail::prepared_value_ok(server_name) &&
           accept_backoff > zero && reject_timeout > zero;
  }
};

// What a server counted, over every connection it is given to (it outlives them all).
struct server_stats {
  std::uint64_t connections = 0, requests = 0, bad_requests = 0, timeouts = 0,
                rejected_connections = 0, pipelined = 0, streamed = 0,
                oversized_heads = 0, // streamed responses whose head did not fit: 500
      no_buffer = 0,                 // connections with no connection buffer: answered with 503
      // Buffered responses whose head, longer than the response buffer's headroom, found no
      // buffer or memory for its own buffers (decision 0124 item 3): answered with 503.
      response_refusals = 0,
                arena_refusals = 0, // requests whose arena's memory refused: 503, closed
      accept_errors = 0,            // accepts that failed (not by stop or a peer's abort)
      invalid_status = 0, // handler statuses outside 200 to 599: answered with 500, closed
      batched = 0;        // responses held to leave with the next one (decision 0052)
  std::uint64_t invalid_config = 0; // connections closed at once: server_config::valid() false
  // Handlers that threw: answered 500 when no head had gone out, else the stream aborted.
  std::uint64_t handler_failures = 0;
  // Accepted connections whose task's frame was refused (out of memory, decision 0124):
  // answered with the busy 503 when a response buffer is free, else closed.
  std::uint64_t frame_refusals = 0;
  std::uint64_t active = 0;    // connections being served now
  std::uint64_t rejecting = 0; // rejected connections closing gracefully now
  // The accept loop's failure path: each connection's end wakes a loop out of descriptors.
  io::accept_gate accept_gate;
};

} // namespace vtr::http
