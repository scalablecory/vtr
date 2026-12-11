// Fuzzes the IPv6 packet path a host runs on input: the fixed header, the extension chain,
// and the ICMPv6 parsers (errors, neighbor discovery, MLD queries). Oracles: what a parser
// returns lies inside the input, and the chain's upper layer ends where the payload does.
#include <cstdint>
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>

namespace {
void inside(std::span<const std::byte> part, std::span<const std::byte> whole) {
  if (part.empty())
    return;
  if (part.data() < whole.data() || part.data() + part.size() > whole.data() + whole.size())
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static std::byte buf[2048];
  if (size > sizeof buf)
    return 0;
  std::memcpy(buf, data, size);
  const std::span<const std::byte> in(buf, size);
  const auto pk = vtr::ip::v6::parse(in);
  if (!pk)
    return 0;
  inside(pk->payload, in);
  vtr::ip::v6::chain_error e;
  const auto c = vtr::ip::v6::walk(*pk, &e);
  if (!c) {
    if (e.pointer >= vtr::ip::v6::header_size + pk->payload.size() && e.pointer != 6)
      __builtin_trap(); // the pointer names a byte of the packet
    return 0;
  }
  inside(c->upper, pk->payload);
  if (c->upper.data() + c->upper.size() != pk->payload.data() + pk->payload.size() &&
      !c->upper.empty())
    __builtin_trap();
  if (c->protocol != vtr::ip::v6::next::icmp6 || c->upper.empty())
    return 0;
  namespace icmp6 = vtr::ip::icmp6;
  const auto msg = c->upper;
  if (auto err = icmp6::parse_error(msg, pk->h.source))
    inside(err->transport, msg);
  if (auto ra = icmp6::nd::parse_ra(pk->h, msg))
    if (ra->opts.prefix_count > icmp6::nd::max_prefixes || ra->opts.dns_count > icmp6::nd::max_dns)
      __builtin_trap();
  (void)icmp6::nd::parse_ns(pk->h, msg);
  (void)icmp6::nd::parse_na(pk->h, msg);
  (void)icmp6::nd::parse_redirect(pk->h, msg);
  (void)icmp6::mld::parse_query(pk->h, msg);
  return 0;
}
