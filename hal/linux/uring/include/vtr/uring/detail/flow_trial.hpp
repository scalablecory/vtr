// Whether this kernel can be trusted with one receive for many arrivals
// (IORING_RECV_MULTISHOT with `len` and `optlen`, which receive.hpp uses). Two things can be
// missing: the bound (Linux 6.17), and the end. When bytes and the peer's end wake the ring
// before it does the work of the first wake, a kernel without "io_uring/poll: fix multishot recv
// missing EOF on wakeup race" (a68ed2df7213, CVE-2026-23473) receives the bytes and never tells
// the end; whoever waits for it waits for ever. Distributions carry such repairs back, so the
// version says little: the trial plays both, over a socket pair and a small ring of its own.
#pragma once

#include <cstdint>

namespace vtr::uring::detail {

// When the bytes and the end come.
enum class flow_order : std::uint8_t {
  while_it_waits, // both after the receive was submitted, before the ring is entered again
  there_before,   // both before it, and it polls first: an order in which Linux 6.18 tells no end,
                  // with the repair too. receive.cpp never submits so. A test of the trial.
};

// One trial. False also when the ring, the sockets or the bound are refused. Waits for nothing.
[[nodiscard]] bool tells_the_end(flow_order order) noexcept;

// The answer for `while_it_waits`, tried once in a process, by the first who asks. Any thread.
[[nodiscard]] bool kernel_flows() noexcept;

} // namespace vtr::uring::detail
