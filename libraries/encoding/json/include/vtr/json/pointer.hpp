// A reader's path as an RFC 6901 JSON Pointer: the location of a bad member in an error
// report (decision 0108 item 5: the `pointer` member of an RFC 9457 problem body).
//
// Each step is "/" and then the array index in decimal, or the member name decoded from
// its JSON escapes with "~" written "~0" and "/" written "~1" (RFC 6901 3 and 4). The
// empty path is "" (the whole document). The pointer is text, not JSON: write it as a
// JSON string with the writer, which escapes what JSON needs.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/json/error.hpp>
#include <vtr/json/reader.hpp>

namespace vtr::json {

// Writes `path` (from `basic_reader::path()`) as a JSON Pointer into `out`; returns it (a
// view of `out`). `error::overflow` when `out` is too small, with `out` partly written.
[[nodiscard]] std::expected<std::string_view, error>
format_pointer(std::span<const path_element> path, std::span<char> out) noexcept;

} // namespace vtr::json
