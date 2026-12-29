// endpoint::consistent: what the endpoint knows of its connections against the connections. A
// source of its own, so that a program that never asks does not have it.
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

bool endpoint::consistent(bool settled) const noexcept {
  std::size_t names = 0, listed = 0, free = 0;
  for (const place_list& l : places_)
    listed += l.size();
  for (std::size_t i = 0; i < slots_.size(); ++i) {
    const connection& c = *slots_[i];
    const detail::seat& s = c.seat_;
    // It is where its state says. A handshake whose address was proven since it was filed is
    // moved when it is met.
    const place at = place_for(c);
    if (s.owner != this || s.number != i || !s.detail::place_hook::linked() ||
        (s.in != at && !(s.in == place::unvalidated && at == place::open)))
      return false;
    free += at == place::free;

    const auto named = [&](detail::name_kind kind, std::span<const std::byte> name) {
      ++names;
      return index_.find(hash(kind, name),
                         [&](std::uint32_t n) { return n == slot_number(s.number); }) != 0;
    };
    std::array<connection_id, max_local_cids + 1> ids;
    for (std::size_t n = c.routing_cids(ids), k = 0; k < n; ++k)
      if (!named(detail::name_kind::id, ids[k].bytes()))
        return false;
    for (const auto& p : c.peer_cids_)
      // One without a name found no memory, or too many have the same.
      if (p.named && !(p.live && p.used && named(detail::name_kind::reset_token, p.token)))
        return false;

    const bool is_ready = s.detail::ready_hook::linked();
    if (at == place::free && (is_ready || s.armed()))
      return false;
    if (settled && at != place::free && !is_ready) {
      const instant due = c.next_timeout();
      if (s.armed() != (due != instant::max()) || (s.armed() && s.when != due))
        return false;
    }
  }
  for (std::size_t r = 0; r < closed_.size(); ++r)
    for (std::size_t k = 0; k < closed_[r].cid_count; ++k, ++names)
      if (index_.find(hash(detail::name_kind::id, closed_[r].cids[k].bytes()),
                      [&](std::uint32_t n) { return n == record_number(r); }) == 0)
        return false;
  return listed == slots_.size() && free == free_ && names == index_.size() && index_.in_order();
}

} // namespace vtr::quic
