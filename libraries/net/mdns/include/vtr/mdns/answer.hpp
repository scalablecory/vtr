// Reads the answer to one question, "which address has grinder.local?", for who asks once and
// follows nothing (RFC 6762 5.1). browse_table (browse.hpp) is for who keeps asking.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>

namespace vtr::mdns {

namespace detail {
// Whether a host can have this address, as far as anybody can tell from outside.
constexpr bool reachable_address(io::ipv4_address a) noexcept {
  return !a.is_any() && !a.is_broadcast() && !a.is_multicast() && !a.is_loopback();
}
} // namespace detail

// The IPv4 address that the response `message` gives for `host`; nothing when it is no
// response, or gives none, takes it back (a TTL of 0) or gives one that no host can have.
// Anything may be in the message: what comes before a broken record counts.
inline std::optional<io::ipv4_address> address_in(std::span<const std::byte> message,
                                                  const dns::name& host) noexcept {
  dns::reader r(message);
  const auto head = r.read_header();
  if (!head || !head->is_response())
    return std::nullopt;
  dns::reader::question asked;
  for (unsigned i = 0; i < head->qdcount; ++i)
    if (!r.read_question(asked))
      return std::nullopt;
  const unsigned records = unsigned{head->ancount} + head->nscount + head->arcount;
  dns::reader::record rr;
  for (unsigned i = 0; i < records && r.read_record(rr); ++i) {
    if (rr.type != dns::type_a || (rr.rclass & 0x7fff) != dns::class_in || rr.ttl == 0 ||
        rr.rdata.size() != 4 || !equal(rr.rname, host))
      continue;
    const io::ipv4_address address{load_be32(rr.rdata.data())};
    if (detail::reachable_address(address))
      return address;
  }
  return std::nullopt;
}

} // namespace vtr::mdns
