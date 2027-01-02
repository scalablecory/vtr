// A Registered I/O stream's state: stream.cpp has its bodies, and receive.cpp's stream is made
// of it, with a receiving half of its own.
#pragma once

#include "native.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/rio/stream.hpp>

namespace vtr::rio::detail {

// A request's id: the receive, or a piece's index above it.
inline constexpr std::uint64_t receive_id = 0;
inline constexpr std::uint64_t first_send_id = 1;

// A piece of a write that Windows holds.
struct piece {
  vtr::lease copy;                 // the buffer it was copied into; empty for one sent in place
  io::lent_write* write = nullptr; // null when the write ended before it
  std::uint32_t size = 0;
  bool busy = false;
};

struct stream_state : socket_state {
  using socket_state::socket_state;

  iocp::socket_handle socket;
  io::lease_read* reader = nullptr; // the outstanding read while it waits
  vtr::lease receiving; // the buffer Windows fills; empty for the slot, or when nobody will read
  vtr::lease queued;    // received bytes that no read has taken yet
  vtr::lease slot;      // where receives wait, the stream's for good; empty without one
  RIO_BUF slot_at{};    // the same, as Windows takes it
  std::uint32_t in_slot = 0; // received bytes there that no read has taken yet
  io::write_list writes;     // pending writes in issue order
  std::array<piece, max_sends> pieces;
  std::uint32_t sends = 0;     // how many of them may be busy
  std::uint32_t busy = 0;      // how many are
  io::error read_failure{};    // the reads after what is queued end with it
  io::error write_failure{};   // a send failed: the pending and later writes end with it
  bool receive_posted = false; // Windows holds a receive
  bool flowing = false;        // the next receive goes into a buffer: the last filled a slot
  bool paused = false;         // the last receive left room in its buffer: a write ends the flow
  bool read_canceled = false;  // the outstanding read's cancel was asked for
  bool ended_by_peer = false;  // the peer's end arrived, after what is queued
  bool sends_deferred = false; // whether commit() has sends to tell of
  bool shut = false;           // the end of the stream was sent
  bool shut_asked = false;     // a shutdown write was issued: later writes end closed
  bool output_broken = false;  // a write was canceled in part: later writes are aborted
  bool closed = false;         // the handle was closed: every operation ends closed

  void completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept override;
  bool run() noexcept override;
  void cut() noexcept override;

  void close_socket() noexcept;
  bool take_slot(std::uint32_t size);
  bool receive_into(RIO_BUF into) noexcept;
  bool post_receive() noexcept;
  bool empty_slot() noexcept;
  std::coroutine_handle<> serve_reader() noexcept;
  void received(std::int32_t status, std::uint32_t bytes) noexcept;
  void close(bool reset) noexcept;
  void close_when_answered() noexcept;

  piece* next_piece(io::lent_write& op) noexcept;
  void commit() noexcept;
  bool send_piece(io::lent_write& op) noexcept;
  void send_more() noexcept;
  bool in_place(const io::lent_write& op) const noexcept;
  void let_go(const io::lent_write& op) noexcept;
  std::optional<io::error> end_of(io::lent_write& front) noexcept;
  bool end_canceled() noexcept;
  bool move_writes() noexcept;
};

// A `State` for the connected `socket`, made of the engine and `more`. Values and throws are
// open_stream's (stream.hpp).
template <class State, class... More>
io::outcome<State*> open_state(engine& on, iocp::native_socket socket,
                               const stream_options& options, More&&... more) {
  if (options.sends == 0 || options.sends > max_sends || on.options().buffer_size == 0)
    io::raise_failure(io::error::invalid_argument);
  auto state = std::make_unique<State>(on, std::forward<More>(more)...);
  state->is_connection = true;
  // One as large as a buffer would save nothing.
  constexpr auto unit = static_cast<std::uint32_t>(vtr::buffer_pool::alignment);
  if (options.slot_bytes != 0 && options.slot_bytes < on.options().buffer_size &&
      !state->take_slot((options.slot_bytes + unit - 1) / unit * unit))
    return std::unexpected(io::error::no_buffer_space);
  if (!on.open_queue(*state, socket, 1, options.sends)) {
    const std::uint32_t why = on.last_refusal().windows_error;
    const io::error code = why != 0 ? iocp::from_win32(why) : io::error::no_buffer_space;
    if (code == io::error::no_buffer_space)
      return std::unexpected(code);
    // Windows' answer for a socket that was not opened for it; a closed one's is `closed`.
    io::raise_failure(code == io::error::unsupported ? io::error::invalid_argument : code);
  }
  state->sends = options.sends;
  on.handle_made();
  return state.release();
}

} // namespace vtr::rio::detail
