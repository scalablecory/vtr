// The transport of stream_test.cpp, which is compiled twice: as tls_stream_test over a simulated
// stream with the receive contract, and with VTR_TLS_READS_LEASES as tls_stream_leases_test over
// the same one with read(lease) alone, which the stream receives from in another way.
#pragma once

#include <cstddef>
#include <utility>
#include <vtr/io/receive_stream.hpp>
#include <vtr/sim/stream.hpp>

namespace rig {

#ifdef VTR_TLS_READS_LEASES
struct link : vtr::sim::stream {
  link(vtr::sim::stream&& whole) noexcept : vtr::sim::stream(std::move(whole)) {}
  void wait(std::size_t = 0) = delete;
};
static_assert(!vtr::io::receive_stream<link>);
inline constexpr bool link_receives = false;
#else
using link = vtr::sim::stream;
inline constexpr bool link_receives = true;
#endif

} // namespace rig
