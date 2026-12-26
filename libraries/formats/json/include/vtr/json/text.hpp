// A value written as JSON into a `std::string`, in one call, for a program with a heap:
//
//   file << json::to_text(settings, json::indented);
#pragma once

#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/json/writer.hpp>

namespace vtr::json {

// A writer's sink that appends to a string, which must outlive it:
//
//   std::string out;
//   json::basic_writer<json::string_sink> w{json::string_sink(out)};
class string_sink {
public:
  explicit string_sink(std::string& out) noexcept : out_(&out) {}
  // False when there is no memory for `bytes`; the writer then says `overflow`.
  bool write(std::string_view bytes) noexcept {
    try {
      out_->append(bytes);
      return true;
    } catch (...) { // std::bad_alloc, or longer than a string can be
      return false;
    }
  }

private:
  std::string* out_;
};

// `to_text`'s second argument: every element and member on a line of its own, two spaces for
// each level, as JavaScript's `JSON.stringify(value, null, 2)` lays it out.
struct indented_t {};
inline constexpr indented_t indented{};

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_unwritten(error why) {
  if (why == error::not_finite || why == error::unnamed_value)
    vtr::raise<vtr::invalid_argument>(why);
  if (why == error::invalid_utf8)
    vtr::raise<vtr::malformed_data>(why);
  vtr::raise<vtr::out_of_space>(why);
}

template <std::size_t Indent, class V>
std::string to_text(const V& value) {
  constexpr writer_options options{.max_depth = depth<V> > 0 ? depth<V> : 1, .indent = Indent};
  std::string text;
  basic_writer<string_sink, options> out{string_sink(text)};
  write(out, value);
  if (const auto why = out.failure())
    raise_unwritten(*why);
  return text;
}

} // namespace detail

// `value` as one JSON text (bind.hpp's `write` says how), without a line break at its end. Throws:
// `invalid_argument` for a NaN or an infinity (`not_finite`) and for an enumeration's value that
// has no name (`unnamed_value`), `malformed_data` (`invalid_utf8`) for a text that is not UTF-8,
// `out_of_space` (`overflow`) when there is no memory for the text. A program that wants a value
// instead calls `write` itself.
template <writable V>
[[nodiscard]] std::string to_text(const V& value) {
  return detail::to_text<0>(value);
}
template <writable V>
[[nodiscard]] std::string to_text(const V& value, indented_t) {
  return detail::to_text<2>(value);
}

} // namespace vtr::json
