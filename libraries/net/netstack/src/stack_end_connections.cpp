// Every connection of the stack ended at once: a machine whose cable was pulled out. Linked only
// by a call of end_connections.
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace internal;

void stack::end_connections() noexcept {
  for (auto& c : conns_) {
    if (!c.in_use || c.c.finished())
      continue;
    c.c.abort();
    flush_conn(c);
    after_change(c);
  }
}

} // namespace vtr::net
