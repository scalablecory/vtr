// A connection that one of several stacks opens gets a local port for which the network card brings
// the answers to that stack's core. Only a composition with such a card links it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/net/receive_spread.hpp>

namespace vtr::net {

using namespace detail;

void stack::next_connect_from(io::ipv6_endpoint to, const receive_spread& rule, int core) noexcept {
  struct search {
    const receive_spread* rule;
    io::ipv6_endpoint to;
    io::ipv4_endpoint to4;
    io::ipv6_address from; // of an IPv6 connection
    std::array<std::byte, 16> local, remote;
    std::size_t length; // of the two
    int core;
    mutable unsigned tries;
  } s{.rule = &rule,
      .to = to,
      .to4 = {},
      .from = {},
      .local = {},
      .remote = {},
      .length = 16,
      .core = core,
      // One free port in `cores` is this core's, and with an even key (receive_spread.hpp) so many
      // that follow each other have some, on up to eight cores. The time of a search is bounded.
      .tries = 1024};
  io::ipv4_endpoint start; // what the search of the connect itself starts from
  if (to.is_v4()) {
    start = s.to4 = to.v4();
    s.length = 4;
    store_be32(s.local.data(), cfg_.ip.address.value);
    store_be32(s.remote.data(), s.to4.address().value);
  } else {
    if (!has_ipv6())
      return;
    s.from = ipv6_source_for(to.address());
    if (s.from.is_any())
      return;
    std::memcpy(s.local.data(), s.from.bytes.data(), 16);
    std::memcpy(s.remote.data(), to.address().bytes.data(), 16);
    // As connect6_awaiter::await_ready (stack_tcp6.cpp): change both.
    std::uint32_t folded = 0;
    for (std::size_t i = 0; i < 16; i += 4)
      folded ^= load_be32(s.remote.data() + i);
    start = {io::ipv4_address{folded}, to.port()};
  }
  const port_check unfit = [](stack& on, std::uint16_t port, const void* ctx) noexcept {
    const auto& it = *static_cast<const search*>(ctx);
    const bool taken = it.length == 4 ? tcp_taken(on, port, &it.to4)
                                      : on.find_conn6(it.from, port, it.to.address(), it.to.port(),
                                                      true) != nullptr;
    if (taken)
      return true;
    if (it.tries == 0)
      return false;
    --it.tries;
    return flow_owner(*it.rule, it.local.data(), it.remote.data(), it.length, port, it.to.port(),
                      6) != it.core;
  };
  if (ephemeral_port(start, unfit, &s) != 0)
    --port_counter_; // the connect tries the port that was found first
}

} // namespace vtr::net
