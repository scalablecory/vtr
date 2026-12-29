// Fuzzes question_stream with what a name server puts on a stream, against the slow model of
// stream_model.hpp: which question gets which answer, when, and when the stream is refused.
#include <cstdint>
#include <span>

#include "stream_model.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (stream_model::run(std::as_bytes(std::span(data, size))).differs)
    __builtin_trap();
  return 0;
}
