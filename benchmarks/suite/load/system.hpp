// What the tool asks its operating system.
#pragma once

#include <cstddef>
#include <vtr/time/time.hpp>

namespace load {

// The processors that this process may use.
[[nodiscard]] std::size_t processors() noexcept;

// Lets this process have as many files open as it may, and says how many connections to one
// server it can then hold: the smaller of what the files and the ports allow.
[[nodiscard]] std::size_t most_connections() noexcept;

// What the calling thread has computed since it began.
[[nodiscard]] vtr::time::duration thread_time() noexcept;

// The calling thread is woken as soon as its time has come, and not up to 50 us later.
void wake_on_time() noexcept;

} // namespace load
