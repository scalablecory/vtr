// An exceptions-based variant of vtr::http::head_parser (libraries/net/http/src/parser.cpp
// at 498d85e8), for research/cxx-exceptions-hot-paths.md. Same validation, same order,
// same limits; a malformed head throws bad_request instead of returning
// head_state::failed with the reason stored in the parser. "Incomplete" stays a value: it
// is the common outcome of every short read, not an error.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http::eh_proto {

// Thrown by value. Not derived from std::exception: catch matching needs only its
// type_info, and the image needs no std::exception vtable.
struct bad_request {
  std::uint16_t status;
  const char* reason;
};

class head_parser {
public:
  // false: incomplete (feed again with more data); true: complete, `out` filled.
  // Throws bad_request.
  bool feed(std::span<const char> data, const limits& lim, request_head& out);
  [[nodiscard]] std::size_t head_size() const noexcept { return end_; }

private:
  void parse(std::string_view head, const limits& lim, request_head& out);
  [[noreturn]] static void too_large(std::string_view head, const limits& lim);
  std::size_t scanned_ = 0;
  std::size_t start_ = 0;
  std::size_t end_ = 0;
};

} // namespace vtr::http::eh_proto
