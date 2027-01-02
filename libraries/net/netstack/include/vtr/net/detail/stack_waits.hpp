// The stack's waiters, its slots' handle ids and its fixed delays and queue sizes, shared by
// stack.hpp's handle classes and the stack (stack.hpp includes this first).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

class stack;

struct wake_hook : list_hook {};

// A suspended socket operation.
struct wait_node : wake_hook, io::cancel_registration {
  [[nodiscard]] bool in_wake_list() const noexcept {
    return static_cast<const wake_hook&>(*this).linked();
  }
  std::coroutine_handle<> handle{};
  wait_node** registered = nullptr; // the slot field pointing at this node
  stack* owner = nullptr;
  bool canceled = false;
};

namespace detail {
// A TCP read's direct-delivery completion survives release of its protocol slot. Also a
// tcp_stream::wait's.
struct read_wait_node : wait_node {
  bool closed = false;      // local detach ended this still-pending TCP read
  std::uint32_t beyond = 0; // as many unread bytes do not wake it: what a wait was told
  std::size_t received = 0; // captured when native input queues the reader's wake
};
inline constexpr std::size_t udp_queue = 8;
// How long a path MTU estimate lasts before the interface MTU is tried again (RFC 1191
// 6.3: about 10 minutes).
inline constexpr time::duration path_mtu_age = time::seconds(600);
// How soon blocked TCP output (no frame, device queue full) is tried again: after 1 ms,
// then twice as long after each retry that is blocked again, up to 64 ms, so a shortage
// that lasts costs about 16 scans a second rather than 1,000. Output that flows resets it.
inline constexpr time::duration tx_retry_delay = time::milliseconds(1);
inline constexpr time::duration tx_retry_max_delay = time::milliseconds(64);
// After how many resumptions a poll ends a turn: it sends the short writes that wait, which
// else would wait for all that the poll resumes.
inline constexpr unsigned turn_resumptions = 64;
// A failing device's receive is retried after 1 ms, doubling to 1 s (device_backoff()).
inline constexpr time::duration rx_retry_delay = time::milliseconds(1);
inline constexpr time::duration rx_retry_max_delay = time::seconds(1);
// An empty receive pool is retried after 1 ms, doubling to 64 ms (receive_loop).
inline constexpr time::duration rx_pool_max_delay = time::milliseconds(64);

// A socket's slot: its 32-bit number and the generation it was taken in.
struct handle_id {
  std::uint32_t index = 0xffffffff;
  std::uint16_t generation = 0;
  [[nodiscard]] bool valid() const noexcept { return index != 0xffffffff; }
};
} // namespace detail

} // namespace vtr::net
