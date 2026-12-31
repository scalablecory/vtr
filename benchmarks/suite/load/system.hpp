// What the tool asks its operating system.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/time/time.hpp>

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

// How long each processor of this computer has worked for its devices so far: in the handlers of
// interrupts, and in what they leave for later, where Windows does the work for the network. One
// for each, by its number; none when the system does not say it, and on Linux, where nobody asks.
[[nodiscard]] std::vector<vtr::time::duration> time_for_devices();

// A UDP socket is to hold up to 4 MB of datagrams that nobody has read yet, or as much as the
// system lets a program have. `socket` is its number, a file's on Linux and a handle's on Windows.
void hold_more(std::intptr_t socket) noexcept;
// Datagrams that came to it when it was full, since it was opened. 0 on Windows, which tells
// nobody.
[[nodiscard]] std::uint64_t dropped_by(std::intptr_t socket) noexcept;

// Whether connections that this side closes leave the system without ports for a while. Windows
// has 16,384, and gives one again after two minutes, to a browser too. There the tool ends its
// connections by a reset, once all that it asked for on them was answered or given up.
#ifdef _WIN32
inline constexpr bool ports_are_few = true;
#else
inline constexpr bool ports_are_few = false;
#endif

} // namespace load
