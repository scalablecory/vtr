// endpoint::consistent: what the endpoint knows of its connections against the connections. A
// source of its own, so that a program that never asks does not have it.
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

bool endpoint::consistent(bool settled) const noexcept {
  std::size_t names = 0, lives = 0;
  std::array<std::size_t, 4> counted{};
  for (std::size_t i = 0; i < slots_.size(); ++i) {
    if (slots_[i] == nullptr)
      continue;
    const connection& c = *slots_[i];
    const detail::seat& s = c.seat_;
    const place at = place_for(c, s.in);
    if (s.owner != this || s.number != i || !s.detail::place_hook::linked() || s.in != at)
      return false;
    ++counted[static_cast<std::size_t>(at) - 1];
    if (s.live != is_live(c))
      return false;
    lives += s.live ? 1 : 0;

    const auto named = [&](detail::name_kind kind, std::span<const std::byte> name) {
      ++names;
      return index_.find(hash(kind, name),
                         [&](std::uint32_t n) { return n == slot_number(s.number); }) != 0;
    };
    std::array<connection_id, max_local_cids + 1> ids;
    for (std::size_t n = c.routing_cids(ids), k = 0; k < n; ++k)
      if (!named(detail::name_kind::id, ids[k].bytes()))
        return false;
    for (const auto& p : c.peer_cids_) {
      const bool wanted = at != place::free && p.live && p.used && p.has_token;
      if (p.named ? !wanted || !named(detail::name_kind::reset_token, p.token)
                  : wanted && !p.unnamed)
        return false;
    }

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
  for (std::size_t p = 0; p < counted.size(); ++p)
    if (places_[p].size() != counted[p] || counts_[p] != counted[p])
      return false;
  return lives == live_ && names == index_.size() && index_.in_order();
}

} // namespace vtr::quic
