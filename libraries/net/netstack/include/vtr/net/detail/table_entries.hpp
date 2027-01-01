// The entries of the stack's smaller tables (stack::tables), which name nothing of `stack`. For
// the stack only (stack.hpp, which includes this).
#pragma once

#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/reassembly.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// An IPv4 datagram being reassembled.
struct reasm_slot {
  vtr::lease buf; // 20-byte IPv4 header, then the payload being reassembled
  io::ipv4_address source{}, destination{};
  std::uint16_t id = 0;
  std::uint8_t protocol = 0;
  time::instant deadline = time::instant::max(); // max(): free; with no buf: discarded
  ip::fragment_tracker tracker{};
};

// A frame that waits for its next hop's hardware address.
struct pending_frame {
  vtr::lease frame; // complete Ethernet frame missing only the destination MAC
  io::ipv4_address next_hop{};
  std::uint32_t seq = 0; // queued order: the oldest gives way (internal::wait_for)
};

// What the path to `dst` takes (RFC 1191).
struct path_mtu_entry {
  io::ipv4_address dst{};
  std::uint16_t mtu = 0; // 0: unused
  time::instant expires = time::instant::max();
};

// A bucket of the 4-tuple index: a probe compares the tag and reads the slot only on a
// match. The tag is the low 32 bits of the four-tuple's keyed hash, so its home bucket is
// `tag & mask` (the index has at most 2^32 buckets) and removal reads no slot.
struct index_entry {
  std::int32_t slot = -1; // a connection's slot number; -1: empty
  std::uint32_t tag = 0;
};

} // namespace vtr::net::detail
