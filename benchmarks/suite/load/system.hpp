// What the tool asks its operating system.
#pragma once

#include <cstddef>
#include <cstdint>

#include "tally.hpp"

namespace load {

// The processors that this process may use.
[[nodiscard]] std::size_t processors() noexcept;

// How many connections this process can hold.
struct most_connections {
  std::size_t files = 0; // to all servers together: each is an open file
  std::size_t ports = 0; // to one address and port of a server: each has a port here
};
// Lets this process have as many files open as it may, and says what it can then hold.
[[nodiscard]] most_connections make_room() noexcept;

// What the calling thread has used since it began. The time in line is 0 where the system does not
// tell it.
[[nodiscard]] thread_use thread_until_now();

// The calling thread is woken as soon as its time has come, and not up to 50 us later.
void wake_on_time() noexcept;

// A UDP socket is to hold up to 4 MB of datagrams that nobody has read yet, or as much as the
// system lets a program have.
void hold_more(int socket) noexcept;
// Datagrams that came to it when it was full, since it was opened.
[[nodiscard]] std::uint64_t dropped_by(int socket) noexcept;

} // namespace load
