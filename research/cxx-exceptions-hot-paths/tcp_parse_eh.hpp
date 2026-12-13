// Exceptions variant of tcp::parse; see tcp_parse_eh.cpp.
#pragma once

#include <vtr/tcp/tcp.hpp>

namespace vtr::tcp::eh_proto {

struct bad_segment {};

// Throws bad_segment.
segment parse(std::span<const std::byte> d, io::ipv4_address src, io::ipv4_address dst,
              bool verify_checksum);

} // namespace vtr::tcp::eh_proto
