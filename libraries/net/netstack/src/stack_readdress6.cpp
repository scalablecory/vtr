// What set_mac (stack_readdress.cpp) leaves to do for IPv6, in a file of its own so that a
// stack without IPv6 links none of it.
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace nd = ip::icmp6::nd;

void stack::announce_ipv6() noexcept {
  if (!has_ipv6())
    return;
  auto v = v6v();
  for (auto& p : v.pending) // their headers have the address before, after the destination
    if (!p.frame.empty())
      ethernet::store_mac(p.frame.bytes().data() + cfg_.mac.bytes.size(), cfg_.mac);
  // RFC 4861 7.2.6: unsolicited, with Override. One for each address: a neighbor that misses
  // it finds the old mapping unreachable and resolves again (7.3).
  for (const auto& a : v.addresses) {
    if (!a.usable())
      continue;
    std::byte m[32]{};
    const std::size_t n = nd::write_na(m, a.address, false, true, cfg_.mac);
    ++v.s->st.neighbor_advertisements_sent;
    (void)send_icmp6(std::span(m, n), a.address, all_nodes6, 255);
  }
  // A switch that watches membership knows none on the new port.
  const time::instant now = clock_.now();
  for (auto& g : v.groups)
    if (g.refs != 0 && !g.leaving && reportable(g.group)) {
      g.reports_left = v6::mld_robustness;
      g.report_at = now;
      note_deadline(now);
    }
}

} // namespace vtr::net
