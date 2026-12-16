// `igmp_query_fuzz`'s oracle for `igmp::parse_query`: what a parsed query must be, given
// the message it came from. Its own header so `ip_igmp_test` can test the oracle on
// hand-built queries: a wrong oracle would let the fuzzer pass a wrong parser.
#pragma once

#include <cstddef>
#include <span>
#include <vtr/ip/igmp.hpp>

namespace vtr::ip::igmp::fuzz {

// The first rule `q`, parsed from `msg`, breaks, or nullptr: its version is the one its
// length says (RFC 3376 7.1); an IGMPv1 query is general with Max Resp Time 100; its group
// is zero or multicast; its sources lie inside `msg`, fill whole addresses, and are none
// for a General Query.
inline const char* query_fault(std::span<const std::byte> msg, const query& q) noexcept {
  if (msg.size() < size || (msg.size() > size && msg.size() < v3_query_size))
    return "a length no version has";
  if ((msg.size() >= v3_query_size) != (q.ver == version::v3))
    return "version not the one its length says";
  if (q.ver == version::v1 && (!q.group.is_any() || q.max_response_ds != 100))
    return "an IGMPv1 query that is not general with 10 s";
  if (!q.group.is_any() && !q.group.is_multicast())
    return "a unicast group";
  if (!q.sources.empty() && (q.sources.data() < msg.data() ||
                             q.sources.data() + q.sources.size() > msg.data() + msg.size()))
    return "sources outside the message";
  if (q.sources.size() % 4 != 0)
    return "sources not whole addresses";
  if (q.group.is_any() && !q.sources.empty())
    return "sources on a General Query";
  return nullptr;
}

} // namespace vtr::ip::igmp::fuzz
