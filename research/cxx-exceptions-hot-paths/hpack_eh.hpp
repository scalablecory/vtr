// An exceptions-based variant of the HPACK decoder (libraries/net/http2: hpack.hpp's
// decode_integer, src/hpack.cpp's huffman_decode, read_string, decode_string and
// decoder::decode, at 498d85e8), for research/cxx-exceptions-hot-paths.md. The chain
// decode -> read_string -> decode_integer and decode -> decode_string -> huffman_decode
// is the deepest synchronous `std::expected` propagation on a vtr per-request path.
// Errors throw hpack_failure; the dynamic table is the library's own (it cannot fail).
#pragma once

#include <cstdint>
#include <span>
#include <vtr/http2/hpack.hpp>

namespace vtr::http2::hpack::eh_proto {

struct hpack_failure {
  error e;
};

// Throws hpack_failure.
std::size_t huffman_decode(std::span<const std::byte> in, std::span<char> out);

class decoder {
public:
  decoder() noexcept = default;
  decoder(dynamic_table& t, std::uint32_t settings_max) noexcept : t_(&t), limit_(settings_max) {}
  // Throws hpack_failure.
  decoded decode(std::span<const std::byte> block, const decode_output& out);

private:
  dynamic_table* t_ = nullptr;
  std::uint32_t limit_ = 4096;
  bool update_required_ = false;
};

} // namespace vtr::http2::hpack::eh_proto
