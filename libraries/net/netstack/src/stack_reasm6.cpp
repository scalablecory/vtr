// IPv6 reassembly (RFC 8200 4.5; overlaps RFC 5722, the first fragment's header chain RFC
// 7112, fragmented neighbor discovery RFC 6980). Reached only through the hooks a sized_stack
// with `ipv6_reassembly` slots sets, so a stack without them links none of it; leases come
// from the pool enable_reassembly gave, shared with IPv4.
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;

void stack::hook_v6_fragment(stack& s, const ip::v6::parsed& pk, const ip::v6::chain& c) noexcept {
  s.v6_on_fragment(pk, c);
}
void stack::hook_v6_reasm_expire(stack& s, time::instant now) noexcept {
  s.v6_expire_reassembly(now);
}

void stack::v6_on_fragment(const ip::v6::parsed& pk, const ip::v6::chain& c) noexcept {
  auto v = v6v();
  auto& st = v.s->st;
  ++st.fragments_received;
  rx_l4_ok_ = false; // a device's verdict covers one frame, never a reassembled packet
  const ip::v6::fragment_info& f = *c.fragment;
  const auto data = c.upper;
  const auto drop = [&] { ++st.fragments_dropped; };
  // RFC 8200 4.5: a fragment that is not the last must hold a multiple of 8 bytes (the
  // error points at the payload length), and none may reach past 65535 bytes of payload
  // (the error points at the fragment offset).
  if (f.more && data.size() % 8 != 0) {
    drop();
    send_icmp6_error(icmp6::type::parameter_problem, ip::v6::param::header_field, 4, pk);
    return;
  }
  if (f.at + std::size_t{f.offset} * 8 + data.size() > 65535) {
    drop();
    send_icmp6_error(icmp6::type::parameter_problem, ip::v6::param::header_field,
                     static_cast<std::uint32_t>(ip::v6::header_size + f.at + 2), pk);
    return;
  }
  // RFC 7112 5: the first fragment holds the whole header chain, the upper-layer header
  // included. A chain cut short is reported as incomplete (code 3); any other fault of the
  // chain as RFC 8200 4 says for it (its own code and pointer, or silence for an option of
  // action 01), as it would be in the whole packet.
  if (f.offset == 0) {
    // The fragmentable part's offset from the IPv6 header, and its first header's Next
    // Header field (the fragment header's).
    const auto base = static_cast<std::uint32_t>(f.at + ip::v6::fragment_header_size);
    const auto field = static_cast<std::uint32_t>(ip::v6::header_size + f.at);
    auto refuse = [&](std::uint8_t code, std::uint32_t pointer, bool report) {
      drop();
      ++st.parameter_problems;
      if (report)
        send_icmp6_error(icmp6::type::parameter_problem, code, pointer, pk,
                         code == ip::v6::param::unrecognized_option);
    };
    if (f.next_header == ip::v6::next::hop_by_hop) { // only right after the IPv6 header (4.1)
      refuse(ip::v6::param::unrecognized_next_header, field, true);
      return;
    }
    ip::v6::parsed inner;
    inner.h = pk.h;
    inner.h.next_header = f.next_header;
    inner.payload = data;
    ip::v6::chain_error err;
    const auto ic = ip::v6::walk(inner, &err);
    if (!ic) {
      if (err.truncated)
        refuse(ip::v6::param::incomplete_chain, 0, true);
      else // the inner walk's pointers are from a header just before `data`
        refuse(err.code, err.pointer == 6 ? field : err.pointer + base, err.icmp);
      return;
    }
    std::size_t need = 0;
    if (ic->protocol == ip::v6::next::tcp)
      need = tcp::header_size;
    else if (ic->protocol == ip::v6::next::udp)
      need = udp::header_size;
    else if (ic->protocol == ip::v6::next::icmp6)
      need = 4;
    if (ic->upper.size() < need) {
      refuse(ip::v6::param::incomplete_chain, 0, true);
      return;
    }
  }
  if (!reasm_pool_) {
    drop();
    return;
  }
  const time::instant now = clock_.now();
  v6::reasm_slot* slot = nullptr;
  for (auto& r : v.reasm)
    if (r.in_use() && r.id == f.id && r.source == pk.h.source &&
        r.destination == pk.h.destination) {
      slot = &r;
      break;
    }
  if (slot && slot->abandoned) { // a later fragment of a discarded packet (RFC 5722 4)
    drop();
    return;
  }
  if (!slot) {
    for (auto& r : v.reasm)
      if (!r.in_use()) {
        slot = &r;
        break;
      }
    if (!slot) { // every slot busy: the packet that started first goes
      slot = &v.reasm[0];
      for (auto& r : v.reasm)
        if (r.deadline < slot->deadline)
          slot = &r;
      ++st.reassembly_evictions;
      ++st.fragments_dropped;
      slot->buf.reset();
      slot->abandoned = false;
    }
    slot->buf = reasm_pool_->try_acquire();
    if (slot->buf.empty() || slot->buf.capacity() <= v6::reasm_room) {
      slot->buf.reset();
      slot->deadline = time::instant::max();
      ++stats_.no_buffer;
      drop();
      return;
    }
    slot->source = pk.h.source;
    slot->destination = pk.h.destination;
    slot->id = f.id;
    slot->next_header = 0;
    slot->first_length = 0;
    slot->deadline = now + v6::reassembly_timeout;
    slot->tracker.reset();
    slot->buf.clear(0);
    (void)slot->buf.append(v6::reasm_room); // the headers' room; the data follows
    recompute_deadline();
  }
  const std::size_t cap = slot->buf.capacity() - v6::reasm_room;
  std::span<std::byte> area{slot->buf.bytes().data() + v6::reasm_room, cap};
  const auto res = slot->tracker.add(area, std::uint32_t{f.offset} * 8, data, f.more);
  using R = ip::fragment_tracker::result;
  if (f.offset == 0 && (res == R::incomplete || res == R::complete)) {
    slot->next_header = f.next_header;
    slot->first_length = static_cast<std::uint16_t>(data.size());
  }
  if (res == R::incomplete)
    return;
  if (res != R::complete) {
    // RFC 5722: overlapping fragments discard the whole packet (RFC 8200 4.5 likewise for
    // the other inconsistencies).
    if (res == R::overlap)
      ++st.reassembly_overlaps;
    drop();
    slot->buf.reset();
    slot->abandoned = true; // until its deadline: the rest of it is dropped as it comes
    return;
  }
  // Complete: an IPv6 header before the fragmentable part (the unfragmentable extension
  // headers were processed with each fragment), delivered from the lease.
  ++st.reassembled;
  vtr::lease d = std::move(slot->buf);
  slot->deadline = time::instant::max();
  const std::uint32_t total = slot->tracker.payload_length();
  d.clear(static_cast<std::uint32_t>(v6::reasm_room - ip::v6::header_size));
  auto all = d.append(static_cast<std::uint32_t>(ip::v6::header_size + total));
  ip::v6::header h = pk.h;
  h.payload_length = static_cast<std::uint16_t>(total);
  h.next_header = slot->next_header;
  ip::v6::write(all, h);
  const auto whole = ip::v6::parse(all);
  if (!whole)
    return;
  ip::v6::chain_error err;
  const auto wc = ip::v6::walk(*whole, &err);
  if (!wc) {
    ++st.parameter_problems;
    if (err.icmp) // as on_ipv6: action 10 is reported even to a group
      send_icmp6_error(icmp6::type::parameter_problem, err.code, err.pointer, *whole,
                       err.code == ip::v6::param::unrecognized_option);
    return;
  }
  if (wc->protocol == ip::v6::next::fragment) { // a fragment within a fragment
    drop();
    return;
  }
  v6_dispatch(d, *whole, *wc, true);
}

void stack::v6_expire_reassembly(time::instant now) noexcept {
  auto v = v6v();
  for (auto& r : v.reasm) {
    if (!r.in_use() || now < r.deadline)
      continue;
    if (r.abandoned) { // its record ends; nothing to report
      r.abandoned = false;
      r.deadline = time::instant::max();
      continue;
    }
    ++v.s->st.reassembly_timeouts;
    ++v.s->st.fragments_dropped;
    // RFC 8200 4.5: time exceeded (reassembly) to the source if the first fragment came,
    // quoting it: its IPv6 and fragment headers and its data.
    if (r.tracker.have_first()) {
      const auto n = static_cast<std::uint32_t>(v6::reasm_room + r.first_length);
      r.buf.clear(0);
      auto b = r.buf.append(std::min<std::uint32_t>(n, r.buf.capacity()));
      if (b.size() == n) {
        ip::v6::header h;
        h.payload_length =
            static_cast<std::uint16_t>(ip::v6::fragment_header_size + r.first_length);
        h.next_header = ip::v6::next::fragment;
        h.hop_limit = 1;
        h.source = r.source;
        h.destination = r.destination;
        ip::v6::write(b, h);
        ip::v6::write_fragment_header(b.subspan(ip::v6::header_size), r.next_header, 0, true, r.id);
        if (const auto q = ip::v6::parse(b))
          send_icmp6_error(icmp6::type::time_exceeded, icmp6::reassembly_time_exceeded, 0, *q);
      }
    }
    r.buf.reset();
    r.deadline = time::instant::max();
  }
}

} // namespace vtr::net
