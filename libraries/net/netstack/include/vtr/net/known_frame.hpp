// Whether a stack has what a received frame is for, for several stacks that share one address and
// do not all listen at the same ports (decision 0289). `steer` (vtr/net/steering.hpp) names one
// owner for each flow, from the addresses and ports alone. Where that one does not know the
// frame, another may: a port that one core alone listens at, or a connection from before it did.
// So who has a frame that is not known asks the next stack, and the last one answers.
#pragma once

#include <cstddef>
#include <span>

namespace vtr::net {

class stack;

// Whether `on` has the connection of this TCP segment, a listener that would take it (a SYN, or an
// acknowledgment that returns a SYN cookie of this stack's), the socket of this datagram, or the
// one that this ICMP error is about. True also for each frame that is none of these, or that is
// malformed: the stack that asks may as well look at it. Reads the stack alone, on its core, and
// checks no checksum: input() does, and drops what is false. Links the stack's TCP and IPv6.
[[nodiscard]] bool knows_frame(stack& on, std::span<const std::byte> frame) noexcept;

} // namespace vtr::net
