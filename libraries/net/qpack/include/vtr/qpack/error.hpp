// QPACK's errors (RFC 9204 6) and their HTTP/3 error codes. Each is input a peer sends,
// a value its caller closes the connection with (decision 0096 item 4.3), never thrown.
#pragma once

#include <cstdint>

namespace vtr::qpack {

// A connection error QPACK names.
enum class error : std::uint8_t {
  decompression_failed, // a field section that cannot be decoded
  encoder_stream_error, // an encoder instruction that cannot be applied
  decoder_stream_error, // a decoder instruction that cannot be applied
};

// The HTTP/3 error code of each (RFC 9204 6, registered in 8.3).
constexpr std::uint64_t error_code(error failure) noexcept {
  switch (failure) {
  case error::decompression_failed:
    return 0x200;
  case error::encoder_stream_error:
    return 0x201;
  case error::decoder_stream_error:
    break;
  }
  return 0x202;
}

} // namespace vtr::qpack
