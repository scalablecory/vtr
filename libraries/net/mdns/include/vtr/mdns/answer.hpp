// Reads the answer to one question, "which address has grinder.local?", for who asks once and
// follows nothing (RFC 6762 5.1). browse_table (browse.hpp) is for who keeps asking.
#pragma once

#include <cstddef>
#include <cstring>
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
constexpr bool reachable_address(const io::ipv6_address& a) noexcept {
  return !a.is_any() && !a.is_multicast() && !a.is_loopback() && !a.is_v4_mapped();
}

// Calls `visit(record)` for each record of the response `message` that is about `host` and good
// for some time; for none when it is no response. What comes before a broken record counts.
template <class Visit>
void each_answer(std::span<const std::byte> message, const dns::name& host, Visit visit) noexcept {
  dns::reader r(message);
  const auto head = r.read_header();
  if (!head || !head->is_response())
    return;
  dns::reader::question asked;
  for (unsigned i = 0; i < head->qdcount; ++i)
    if (!r.read_question(asked))
      return;
  const unsigned records = unsigned{head->ancount} + head->nscount + head->arcount;
  dns::reader::record rr;
  for (unsigned i = 0; i < records && r.read_record(rr); ++i)
    if ((rr.rclass & 0x7fff) == dns::class_in && rr.ttl != 0 && equal(rr.rname, host))
      visit(rr);
}
} // namespace detail

// The addresses that a response gives for one host, the first of each kind.
struct answered_addresses {
  std::optional<io::ipv4_address> four;
  std::optional<io::ipv6_address> six, link_local; // a link-local one is good on its link alone
};

// What the response `message` gives for `host`; nothing when it is no response, or gives none,
// takes it back (a TTL of 0) or gives one that no host can have. Anything may be in the message.
inline answered_addresses addresses_in(std::span<const std::byte> message,
                                       const dns::name& host) noexcept {
  answered_addresses out;
  detail::each_answer(message, host, [&](const dns::reader::record& rr) {
    if (rr.type == dns::type_a && rr.rdata.size() == 4) {
      const io::ipv4_address address{load_be32(rr.rdata.data())};
      if (!out.four && detail::reachable_address(address))
        out.four = address;
    } else if (rr.type == dns::type_aaaa && rr.rdata.size() == 16) {
      io::ipv6_address address;
      std::memcpy(address.bytes.data(), rr.rdata.data(), address.bytes.size());
      auto& held = address.is_link_local() ? out.link_local : out.six;
      if (!held && detail::reachable_address(address))
        held = address;
    }
  });
  return out;
}

// The IPv4 address alone.
inline std::optional<io::ipv4_address> address_in(std::span<const std::byte> message,
                                                  const dns::name& host) noexcept {
  return addresses_in(message, host).four;
}

} // namespace vtr::mdns
