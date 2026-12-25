// A place in a text that lies in several pieces.
#pragma once

#include <cstddef>

namespace vtr::parse {

// Where a run over a list of buffers stopped: a buffer's index and the offset in it.
struct position {
  std::size_t buffer = 0;
  std::size_t offset = 0;
};

} // namespace vtr::parse
