// Windows' Registered I/O (decision 0213) beside the completion port (vtr/iocp/port.hpp):
// sockets whose sends and receives go through queues shared with Windows, from memory that
// was registered before. An engine is that memory and the one completion queue of its
// sockets: TCP streams (stream.hpp) and UDP sockets (datagram.hpp). The port's loop drives
// it; a thread that waits on the port waits for these sockets too.
//
// What it holds grows with use and is kept: the buffers by regions (registered_pool.hpp),
// the completion queue by doubling, when a socket is made. Neither happens on the path of a
// packet that finds a buffer. No limit is set unless the composition sets one
// (engine_options). What cannot be had is answered at once, and last_refusal() says what it
// was.
//
// Closing a connection. Windows resets the connection of a registered socket that is closed
// before the peer has closed its side, and a peer loses what it has not read by then. So a
// closed stream (tcp_stream::close) sends its end and keeps its socket until the peer's end
// arrives; it counts as a connection until then. A peer that sends none is cut off with a
// reset after close_wait, or earlier, the oldest first, when a new socket would otherwise be
// refused: at the limit of connections, or when Windows has no memory for its queue.
// stats() counts how the closes ended.
//
// Lifetime: the port outlives the engine and the engine outlives its sockets. Destroying it
// resets the connections still closing, and blocks until Windows has let go of the memory.
// One thread uses all of them.
//
// Sources: Microsoft's documentation of the RIO functions (mswsock.h); what it does not say
// is in decision 0213, as measured.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/core/intrusive.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rio/registered_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rio {

// How an engine works, and its limits. The first two have no default: they are the
// composition's to decide.
struct engine_options {
  // The bytes of each buffer that the streams receive into and send from, 0 for an engine
  // without streams.
  std::uint32_t buffer_size;
  time::duration close_wait; // how long a closed stream waits for its peer's end; above 0
  // Limits; 0 for none.
  std::uint32_t connections = 0; // streams, the ones that are closing included
  std::size_t locked_bytes = 0;  // registered memory, that of the UDP sockets included
};

// Counters an engine keeps; only the engine writes them.
struct engine_stats {
  std::uint64_t completions = 0; // requests that ended
  std::uint64_t notifies = 0;    // packets asked for, so that a sleeping port wakes
  std::uint64_t commits = 0;     // batches of deferred requests handed to Windows
  std::uint64_t no_buffer = 0;   // operations ended no_buffer_space: no buffer to be had
  // How closed connections ended: the peer's end arrived; the peer reset the connection or
  // sent data that nobody reads any more; close_wait passed; a new socket needed the place.
  std::uint64_t closed_clean = 0;
  std::uint64_t closed_by_peer = 0;
  std::uint64_t closed_expired = 0;
  std::uint64_t closed_evicted = 0;
};

namespace detail {
struct socket_state;
struct receive_state;
// A receiving stream's place in the line for registered memory.
struct line_place : list_hook {};
} // namespace detail

// The registered memory and the completion queue (the header comment).
class engine {
public:
  // Throws: invalid_argument for an option out of range, or (unsupported) on a Windows
  // without Registered I/O; std::bad_alloc; out_of_space or io_failure when Windows refuses
  // the memory or the queue.
  engine(iocp::port& port, const engine_options& options);
  engine(const engine&) = delete;
  engine& operator=(const engine&) = delete;
  // Panics when a socket of the engine still exists.
  ~engine();

  [[nodiscard]] iocp::port& owner() const noexcept { return port_; }
  // The registered buffers. Bytes written from one of them are sent from where they are;
  // others are copied into one first.
  [[nodiscard]] vtr::buffer_pool& buffers() noexcept { return pool_; }
  [[nodiscard]] const engine_options& options() const noexcept { return options_; }
  [[nodiscard]] const engine_stats& stats() const noexcept { return stats_; }
  // What the engine was refused last, by a limit or by the system.
  [[nodiscard]] const refusal& last_refusal() const noexcept { return refused_; }
  // The requests that open sockets may have under way, and the room for them.
  [[nodiscard]] std::uint32_t reserved() const noexcept { return reserved_; }
  [[nodiscard]] std::uint32_t queue_size() const noexcept { return queue_size_; }
  // Streams whose Windows socket is open, and those of them that wait for their peer's end.
  [[nodiscard]] std::uint32_t connections() const noexcept { return connections_; }
  [[nodiscard]] std::uint32_t closing() const noexcept { return closing_; }
  // The memory registered now, that of the UDP sockets included.
  [[nodiscard]] std::size_t locked_bytes() const noexcept { return account_.used; }
  // At least half of engine_options::locked_bytes is registered: who may be silent gets no
  // buffer on a guess. Never without a limit.
  [[nodiscard]] bool nears_limit() const noexcept {
    return account_.limit != 0 && account_.used >= account_.limit / 2;
  }

  // For the sockets (src/).
  // Makes `state` a socket of the engine with a request queue on `socket`, cutting off
  // closing connections where that makes room. False when refused: last_refusal() says by
  // what.
  [[nodiscard]] bool open_queue(detail::socket_state& state, iocp::native_socket socket,
                                std::uint32_t receives, std::uint32_t sends) noexcept;
  // Registered memory of a socket's own; empty when refused.
  [[nodiscard]] registered_memory lock(std::size_t bytes) noexcept {
    return registered_memory::lock(account_, bytes, refused_);
  }
  // Has the state's run() called from the loop, before the port sleeps.
  void due(detail::socket_state& state) noexcept;
  // A request was handed to Windows.
  void started(detail::socket_state& state) noexcept;
  // The state's Windows socket was closed: its place is free, its requests are ending.
  void socket_closed(detail::socket_state& state) noexcept;
  // The state's connection waits for the peer's end; no longer.
  void begin_closing(detail::socket_state& state) noexcept;
  void end_closing(detail::socket_state& state) noexcept;
  // Frees the state once its handle, its requests and its events are gone.
  void release_if_done(detail::socket_state& state) noexcept;
  void handle_made() noexcept { ++handles_; }
  void handle_gone() noexcept { --handles_; }
  [[nodiscard]] engine_stats& counts() noexcept { return stats_; }
  [[nodiscard]] const registered_pool& regions() const noexcept { return pool_; }
  // The pool of the streams' slots of `size` bytes (stream_options::slot_bytes), made for the
  // first stream that asks; the receiving streams' (receive.hpp), which have a promised_slot
  // each, is another one. Throws: std::bad_alloc.
  [[nodiscard]] registered_pool& slots(std::uint32_t size, bool promised = false);
  // Registered bytes that nobody reads, for the receive that waits for a peer's end.
  [[nodiscard]] const registered_memory& unread() const noexcept { return unread_; }
  static constexpr std::size_t unread_bytes = 64;
  // Whether receiving streams (receive.hpp) stand in line for registered memory.
  [[nodiscard]] bool has_line() const noexcept { return !line_.empty(); }
  // Requests that Windows has not ended.
  [[nodiscard]] std::uint32_t outstanding() const noexcept { return outstanding_; }

private:
  // The port's packet_source. It outlives the engine when its packet is still to come.
  struct notice;
  friend struct detail::receive_state; // the line

  bool make_room(std::uint32_t requests) noexcept;
  bool evict() noexcept;
  bool pass(bool blocking) noexcept;
  bool run_due() noexcept;
  bool collect() noexcept;
  void cut_off(detail::socket_state& state, std::uint64_t& count) noexcept;
  void notify() noexcept;

  iocp::port& port_;
  engine_options options_;
  refusal refused_;
  memory_account account_;
  registered_memory unread_;
  registered_pool pool_;
  std::vector<registered_pool*> slots_; // owned, one for each size that streams asked for
  void* queue_ = nullptr;               // the RIO_CQ, with room for queue_size_ completions
  notice* notice_ = nullptr;            // owned, until its packet if one is due
  bool notified_ = false;               // a packet was asked for and has not arrived
  // The receiving streams that found no memory to wait in (receive.cpp): the first is due in each
  // pass, and the others only once they are first.
  intrusive_list<detail::line_place> line_;
  std::uint32_t queue_size_ = 0;  // at least reserved_ and draining_ together
  std::uint32_t reserved_ = 0;    // by sockets that are open or closing
  std::uint32_t outstanding_ = 0; // requests Windows has not ended
  std::uint32_t draining_ = 0;    // those of them whose socket is closed
  std::uint32_t handles_ = 0;     // stream and socket objects over the engine
  std::uint32_t connections_ = 0;
  std::uint32_t closing_ = 0;
  detail::socket_state* due_head_ = nullptr;
  detail::socket_state* due_tail_ = nullptr;
  detail::socket_state* oldest_ = nullptr; // the closing connections, by age
  detail::socket_state* newest_ = nullptr;
  engine_stats stats_{};
};

} // namespace vtr::rio
