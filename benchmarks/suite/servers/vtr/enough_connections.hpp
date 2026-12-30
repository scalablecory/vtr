// Whether each processor gets a connection to PostgreSQL, for the shop on several of them.
#pragma once

#include <cstdint>
#include <format>
#include <string>

namespace shop {

// Why the shop cannot run on so many cores, each of which needs a connection. Empty when it can.
inline std::string too_few_connections(std::uint32_t most, std::uint32_t cores) {
  if (most >= cores)
    return {};
  return std::format("--connections {} is fewer than its {} processors: give at least {}, or "
                     "start it with fewer, as in: taskset -c 0-{} shop ...",
                     most, cores, cores, most - 1);
}

} // namespace shop
