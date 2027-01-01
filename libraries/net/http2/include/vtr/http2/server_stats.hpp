// What an HTTP/2 server counts. server.hpp includes it.
#pragma once

#include <cstdint>
#include <vtr/http2/connection.hpp>
#include <vtr/io/accept_gate.hpp>

namespace vtr::http2 {

// The counts of the connections that were given it, which it must outlive. They change it.
struct server_stats {
  std::uint64_t connections = 0, requests = 0, responses = 0,
                no_buffer = 0, // connections closed for want of their input or output buffer
      refused_no_buffer = 0,   // streams refused or failed: max_request_buffers, or no body buffer
      buffers_peak = 0,        // the most conn_pool buffers one connection held at once
      too_large = 0,           // answered 431: fields over the limits
      arena_refusals = 0,      // answered 503: the request arena's memory refused
      body_too_large = 0,      // answered 413
      no_response_buffer = 0,  // answered 503 without a body; a streamed one reset after its head
      oversized_heads = 0,     // fields too large or HTTP/2 cannot carry: 500 (trailers: reset)
      invalid_status = 0,      // handler statuses outside 200-599: answered 500
      timeouts = 0, accept_errors = 0, rejected_connections = 0;
  std::uint64_t invalid_config = 0; // streams closed at once: server_config::valid() is false
  // Handlers that threw: answered by their failure_response, or a bare 500.
  std::uint64_t handler_failures = 0;
  // Awaited handlers not started for want of their task's frame: answered 503. And streaming
  // ones whose response's end had none: the same, or a reset after the head.
  std::uint64_t no_frame = 0;
  // Connections whose task's frame (serve()), or a frame the task needed, was refused (out of
  // memory, decision 0124): closed, counted, their handlers stopped and awaited first.
  std::uint64_t frame_refusals = 0;
  // Streams refused (REFUSED_STREAM) because as many as the connection may have open
  // (connection::stream_limit) were held, some of them reset while their awaited handlers were
  // still running.
  std::uint64_t refused_no_slot = 0;
  // Streams refused (REFUSED_STREAM, not processed: the client may retry them) because they
  // opened after the server's stop (or `ending`), between its two GOAWAY frames.
  std::uint64_t refused_stopping = 0;
  // Pulled bodies (streaming and pulling handlers): DATA that did not fit its stream's
  // body_buffers (a peer over the window before it acknowledged our SETTINGS) parked, and
  // the streams reset (CANCEL) when it still did not fit after read_timeout.
  std::uint64_t parked = 0, parked_resets = 0;
  std::uint64_t request_timeouts = 0; // requests that arrived past server_config::request_timeout
  std::uint64_t window_timeouts = 0;  // streams reset for a wait past server_config::window_timeout
  std::uint64_t stop_timeouts = 0;    // streamed responses reset a write_timeout after the stop
  std::uint64_t active = 0;
  http2::stats protocol; // every connection's core counts here
  // serve()'s failure path: each connection's end wakes an accept out of descriptors.
  io::accept_gate accept_gate;
};

} // namespace vtr::http2
