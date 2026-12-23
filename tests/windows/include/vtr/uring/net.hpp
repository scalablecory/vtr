// The names of `vtr::uring`'s sockets, meaning `vtr::iocp`'s: the programs in
// tests/windows/CMakeLists.txt are written for io_uring and compile here as they are. On
// the include path before io_uring's own headers, whose legacy.hpp adds the old forms.
#pragma once

#include <vtr/iocp/net.hpp>

namespace vtr::uring {
using namespace vtr::iocp;

// The port, started as those programs start a ring.
struct ring : iocp::port {
  static io::result<void> init() noexcept { return {}; } // the port is ready once it is made
};
} // namespace vtr::uring
