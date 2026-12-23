// Registered I/O's functions, and what the engine knows of a socket, for the backend's
// sources.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Winsock's headers come before Windows.h, which would bring in the older Winsock.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <mswsock.h>

#include <Windows.h>

#include <coroutine>
#include <vtr/rio/engine.hpp>

namespace vtr::rio {

// Winsock hands them out at run time; the first engine asks. Tests replace them.
RIO_EXTENSION_FUNCTION_TABLE& functions() noexcept;

// The io::error of the last Winsock call that failed.
inline io::error last_error() noexcept {
  return iocp::from_win32(static_cast<std::uint32_t>(::WSAGetLastError()));
}

// The engine's last refusal as a failure: out_of_space for a limit, std::bad_alloc for the
// system's memory, else what Windows said.
[[noreturn]] void raise_refusal(const refusal& why);

// `size` registered bytes at `at`, as the RIO functions take them.
inline RIO_BUF part(const registered_memory& memory, const std::byte* at,
                    std::size_t size) noexcept {
  RIO_BUF out;
  out.BufferId = static_cast<RIO_BUFFERID>(memory.id());
  out.Offset = static_cast<ULONG>(at - memory.bytes().data());
  out.Length = static_cast<ULONG>(size);
  return out;
}

namespace detail {

// A socket's state, which outlives its handle until Windows has ended its last request.
struct socket_state {
  explicit socket_state(engine& of) noexcept : on(&of) {}
  socket_state(const socket_state&) = delete;
  socket_state& operator=(const socket_state&) = delete;
  virtual ~socket_state() = default;
  // The request `id` ended: `status` 0 or a Windows error code.
  virtual void completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept = 0;
  // Called from the loop after engine::due. True when it resumed a coroutine.
  virtual bool run() noexcept = 0;
  // Resets the connection: every request of the socket ends at once.
  virtual void cut() noexcept = 0;

  [[nodiscard]] RIO_RQ requests() const noexcept { return static_cast<RIO_RQ>(queue); }

  engine* on;
  void* queue = nullptr;         // the RIO_RQ, gone with the socket
  std::uint32_t share = 0;       // of the completion queue, while the socket is open
  bool is_connection = false;    // a stream: engine_options::connections counts it
  std::uint32_t outstanding = 0; // requests Windows has not ended
  unsigned in_event = 0;         // calls into the state under way (nested)
  bool handle_gone = false;      // no stream or socket object refers to it
  bool open = false;             // its Windows socket is
  bool is_due = false;           // on the engine's list for run()
  bool is_closing = false;       // on the engine's list of closing connections
  socket_state* due_next = nullptr;
  socket_state* older = nullptr;
  socket_state* newer = nullptr;
  time::instant closing_until{};
};

// Runs `body`, which may resume coroutines, with the state held; frees it if it is done.
template <class Body>
void in_event(socket_state& state, Body body) noexcept {
  ++state.in_event;
  body();
  --state.in_event;
  state.on->release_if_done(state);
}

// Resumes the coroutine of an operation that ended, if it has one. True when it did.
inline bool resume(std::coroutine_handle<> waiter) noexcept {
  if (!waiter)
    return false;
  waiter.resume();
  return true;
}

} // namespace detail
} // namespace vtr::rio
