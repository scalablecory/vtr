// Windows' Registered I/O (decision 0213) beside the completion port (vtr/iocp/port.hpp):
// sockets whose sends and receives go through queues shared with Windows, from memory it
// was given once. An engine is that memory and the one completion queue of its sockets:
// TCP streams (stream.hpp) and UDP sockets (datagram.hpp). The port's loop drives it; a
// thread that waits on the port waits for these sockets too.
//
// Bounds, each set by the composition and answered at once when it is reached:
// - requests: the sends and receives that every socket together may have under way. A socket
//   takes its share when it is made and gives it back when its Windows socket is closed.
// - buffers: the registered memory, which Windows keeps in RAM.
//
// Closing a connection. Windows resets the connection of a registered socket that is closed
// before the peer has closed its side, and a peer loses what it has not read by then. So a
// closed stream (tcp_stream::close) sends its end and keeps its socket, and its share of
// `requests`, until the peer's end arrives. A peer that sends none is cut off with a reset
// after close_wait, or earlier, the oldest first, when a new socket finds no share free.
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
#include <vtr/iocp/port.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rio {

// What an engine may use. No field has a default: each is the composition's to decide, and
// a value of 0 is refused (only `buffers` may be 0, for an engine without streams).
struct engine_limits {
  std::uint32_t requests;    // see above: a stream takes 1 + its sends, a UDP socket its two depths
  std::uint32_t buffers;     // how many buffers the streams receive into and send from
  std::uint32_t buffer_size; // the bytes of each
  time::duration close_wait; // how long a closed stream waits for its peer's end
};

// Counters an engine keeps; only the engine writes them.
struct engine_stats {
  std::uint64_t completions = 0; // requests that ended
  std::uint64_t notifies = 0;    // packets asked for, so that a sleeping port wakes
  std::uint64_t commits = 0;     // batches of deferred requests handed to Windows
  std::uint64_t no_buffer = 0;   // operations ended no_buffer_space: every buffer in use
  // How closed connections ended: the peer's end arrived; the peer reset the connection or
  // sent data that nobody reads any more; close_wait passed; a new socket needed the share.
  std::uint64_t closed_clean = 0;
  std::uint64_t closed_by_peer = 0;
  std::uint64_t closed_expired = 0;
  std::uint64_t closed_evicted = 0;
};

// Pages registered with Windows, in RAM until this is destroyed. Windows must have finished
// with them by then.
class registered_memory {
public:
  registered_memory() noexcept = default;
  // Throws: std::bad_alloc; invalid_argument for more than Windows registers at once
  // (4 GiB); out_of_space or io_failure when Windows refuses.
  explicit registered_memory(std::size_t bytes);
  registered_memory(const registered_memory&) = delete;
  registered_memory& operator=(const registered_memory&) = delete;
  ~registered_memory();
  [[nodiscard]] std::span<std::byte> bytes() const noexcept { return {base_, size_}; }
  [[nodiscard]] void* id() const noexcept { return id_; } // the RIO_BUFFERID
  [[nodiscard]] bool contains(std::span<const std::byte> part) const noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(part.data());
    const auto from = reinterpret_cast<std::uintptr_t>(base_);
    return at >= from && at - from <= size_ && part.size() <= size_ - (at - from);
  }

private:
  std::byte* base_ = nullptr;
  std::size_t size_ = 0;
  void* id_ = nullptr;
};

namespace detail {
struct socket_state;
}

// The registered memory and the completion queue (the header comment).
class engine {
public:
  // Throws: invalid_argument for a limit of 0, or (unsupported) on a Windows without
  // Registered I/O; std::bad_alloc; out_of_space or io_failure when Windows refuses the
  // memory or the queue.
  engine(iocp::port& port, const engine_limits& limits);
  engine(const engine&) = delete;
  engine& operator=(const engine&) = delete;
  // Panics when a socket of the engine still exists.
  ~engine();

  [[nodiscard]] iocp::port& owner() const noexcept { return port_; }
  // The registered buffers. Bytes written from one of them are sent from where they are;
  // others are copied into one first.
  [[nodiscard]] vtr::buffer_pool& buffers() noexcept { return pool_; }
  [[nodiscard]] const engine_limits& limits() const noexcept { return limits_; }
  [[nodiscard]] const engine_stats& stats() const noexcept { return stats_; }
  // The requests that sockets hold a share for, of limits().requests.
  [[nodiscard]] std::uint32_t reserved() const noexcept { return reserved_; }
  // The closed connections that wait for their peer's end.
  [[nodiscard]] std::uint32_t closing() const noexcept { return closing_; }
  // The memory Windows keeps in RAM for the engine; each UDP socket adds its own.
  [[nodiscard]] std::size_t locked_bytes() const noexcept { return memory_.bytes().size(); }

  // For the sockets (src/).
  // Takes a share of `requests`, cutting off closing connections for it: false when open
  // sockets hold too much.
  [[nodiscard]] bool reserve(std::uint32_t requests) noexcept;
  void unreserve(std::uint32_t requests) noexcept { reserved_ -= requests; }
  // The request queue of `socket`, for `state` with its share: false with WSAGetLastError().
  [[nodiscard]] bool open_queue(detail::socket_state& state, iocp::native_socket socket,
                                std::uint32_t receives, std::uint32_t sends) noexcept;
  // Has the state's run() called from the loop, before the port sleeps.
  void due(detail::socket_state& state) noexcept;
  // A request was handed to Windows.
  void started(detail::socket_state& state) noexcept;
  // The state's Windows socket was closed: its share is free, its requests are ending.
  void socket_closed(detail::socket_state& state) noexcept;
  // The state's connection waits for the peer's end; no longer.
  void begin_closing(detail::socket_state& state) noexcept;
  void end_closing(detail::socket_state& state) noexcept;
  // Frees the state once its handle, its requests and its events are gone.
  void release_if_done(detail::socket_state& state) noexcept;
  void handle_made() noexcept { ++handles_; }
  void handle_gone() noexcept { --handles_; }
  [[nodiscard]] engine_stats& counts() noexcept { return stats_; }
  [[nodiscard]] const registered_memory& memory() const noexcept { return memory_; }
  // Registered bytes that nobody reads, for the receive that waits for a peer's end.
  static constexpr std::size_t unread_bytes = 64;

private:
  // The port's packet_source. It outlives the engine when its packet is still to come.
  struct notice;

  bool pass(bool blocking) noexcept;
  bool run_due() noexcept;
  bool collect() noexcept;
  void cut_off(detail::socket_state& state, std::uint64_t& count) noexcept;
  void notify() noexcept;

  iocp::port& port_;
  engine_limits limits_;
  registered_memory memory_; // the unread bytes, then the pool's
  vtr::buffer_pool pool_;
  void* queue_ = nullptr;         // the RIO_CQ: room for twice limits_.requests
  notice* notice_ = nullptr;      // owned, until its packet if one is due
  bool notified_ = false;         // a packet was asked for and has not arrived
  bool packet_sure_ = false;      // something ended since, so the packet is on its way
  std::uint32_t reserved_ = 0;    // by sockets that are open or closing
  std::uint32_t outstanding_ = 0; // requests Windows has not ended
  std::uint32_t draining_ = 0;    // those of them whose socket is closed
  std::uint32_t handles_ = 0;     // stream and socket objects over the engine
  std::uint32_t closing_ = 0;
  detail::socket_state* due_head_ = nullptr;
  detail::socket_state* due_tail_ = nullptr;
  detail::socket_state* oldest_ = nullptr; // the closing connections, by age
  detail::socket_state* newest_ = nullptr;
  engine_stats stats_{};
};

} // namespace vtr::rio
