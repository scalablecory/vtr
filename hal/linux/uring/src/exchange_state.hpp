// Private ordinary exchange state and completion seam, shared with bounded event tests.
#pragma once

#include <vtr/uring/exchange.hpp>

namespace vtr::uring::detail {

// Owned until the handle and every kernel operation have released it.
struct exchange_state : buffer_waiter {
  ring* owner = nullptr;            // the ring its operations go through
  buffer_ring* bufs = nullptr;      // where its receives take buffers
  int fd = -1;                      // the socket; -1 once closed
  io::lease_read* reader = nullptr; // the outstanding read while it waits
  vtr::lease queued;                // a received buffer no read has taken yet
  io::write_list writes;            // pending writes in issue order; the front is sending
  ring::table_type::slot* recv_slot = nullptr; // the receive in flight
  ring::table_type::slot* send_slot = nullptr; // the front write's send in flight
  ring::table_type::slot* kick_slot = nullptr; // the NOP in flight
  std::uint64_t published_seen = 0; // the buffer ring's published count when recv was submitted
  io::error read_failure{};         // a receive failed: reads after the queue end with it
  io::error write_failure{};        // a send failed: the writes after it end with it
  exchange_stats stats;
  unsigned in_event = 0;      // completion handlers of this state running (nested)
  bool eof = false;           // the peer's output ended after what is queued
  bool read_canceled = false; // the outstanding read's cancel was asked for
  bool closed = false;        // close_exchange ran: operations end with closed
  bool write_shut = false;    // a shutdown write was issued: later writes end with closed
  bool output_broken = false; // a write was canceled partway: later writes are aborted
  bool handle_gone = false;   // release_exchange ran
};

// Linux io_sendmsg_prep stores SQE length in int and rejects negative lengths.
// A shorter kernel acceptance is handled by the ordinary completion path.
constexpr std::uint32_t exchange_send_length(std::size_t remaining) noexcept {
  constexpr std::size_t maximum = 0x7fffffff;
  return static_cast<std::uint32_t>(remaining > maximum ? maximum : remaining);
}

// The terminal SEND event body; the caller holds the state's event lifetime guard.
void complete_exchange_send(exchange_state& st, std::int64_t result) noexcept;

} // namespace vtr::uring::detail
