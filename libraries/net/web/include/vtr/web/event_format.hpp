// The event stream's framing (decision 0117 item 4; WHATWG HTML 9.2.6, interpreting an
// event stream): what a server-sent events route writes, formatted into the caller's
// characters. It only formats; nothing here reads a client's bytes.
//
//   event:<name>      when the name is not empty
//   id:<id>           when an id is given (an empty one resets the client's last id)
//   data:<line>       one per line of the data, split at LF, CR or CRLF (none: one empty)
//   (blank line)      dispatches the event
//
// A comment is `:` and its text, one per line of the text, with no blank line (the client
// ignores it: a keep-alive). `retry:<ms>` sets the client's reconnection time. Every line
// ends with LF; the stream has no byte-order mark. A name or id holding LF or CR, or an id
// holding NUL (which the client ignores), would let a field start a line of its own: it
// is refused with `invalid_argument`, before anything is written.
//
// Each format function takes `out` of at least the matching `*_size` characters and
// returns how many it wrote. A program that does not include this header has none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// One event (the header comment): its data, its type (`name`, empty for the client's
// default "message") and its id (none: the client keeps its last).
struct server_event {
  std::string_view data{};
  std::string_view name{};
  std::optional<std::string_view> id{};
};

namespace event_detail {

// The length of the line at the front of `text` and of its end (0 at the text's end, 1
// for LF or CR, 2 for CRLF).
struct line_split {
  std::size_t length;
  std::size_t end;
};
constexpr line_split split_line(std::string_view text) noexcept {
  const std::size_t at = text.find_first_of("\r\n");
  if (at == std::string_view::npos)
    return {text.size(), 0};
  const bool crlf = text[at] == '\r' && at + 1 < text.size() && text[at + 1] == '\n';
  return {at, crlf ? std::size_t{2} : std::size_t{1}};
}

// The characters of `text` as lines each led by `field` (`data:` or `:`), each ended
// with LF; `out` null counts them only.
constexpr std::size_t put_lines(std::string_view field, std::string_view text, char* out) noexcept {
  std::size_t written = 0;
  const auto put = [&](std::string_view s) {
    if (out != nullptr)
      for (std::size_t i = 0; i < s.size(); ++i)
        out[written + i] = s[i];
    written += s.size();
  };
  for (;;) {
    const line_split line = split_line(text);
    put(field);
    put(text.substr(0, line.length));
    put("\n");
    if (line.end == 0)
      return written;
    text.remove_prefix(line.length + line.end);
  }
}

// A field's value with LF, CR or (for an id) NUL in it: refused (the header comment).
inline void check_field(std::string_view value, bool is_id) {
  if (value.find_first_of("\r\n") != std::string_view::npos ||
      (is_id && value.find('\0') != std::string_view::npos))
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
}

// The event's characters into `out`, or counted only when it is null.
constexpr std::size_t put_event(const server_event& event, char* out) noexcept {
  std::size_t written = 0;
  if (!event.name.empty())
    written += put_lines("event:", event.name, out);
  if (event.id)
    written += put_lines("id:", *event.id, out == nullptr ? nullptr : out + written);
  written += put_lines("data:", event.data, out == nullptr ? nullptr : out + written);
  if (out != nullptr)
    out[written] = '\n';
  return written + 1;
}

} // namespace event_detail

// The characters format_event writes for `event`.
// Throws: `invalid_argument` when its name or id would start a line (the header comment).
inline std::size_t event_size(const server_event& event) {
  event_detail::check_field(event.name, false);
  if (event.id)
    event_detail::check_field(*event.id, true);
  return event_detail::put_event(event, nullptr);
}

// Writes `event` into `out`, which holds at least event_size(event) characters, and
// returns how many it wrote.
// Throws: `invalid_argument` when its name or id would start a line, and
// `invalid_argument` when `out` is shorter than the event; nothing is written then.
inline std::size_t format_event(const server_event& event, std::span<char> out) {
  if (event_size(event) > out.size())
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  return event_detail::put_event(event, out.data());
}

// The characters format_comment writes for `text`.
constexpr std::size_t comment_size(std::string_view text) noexcept {
  return event_detail::put_lines(":", text, nullptr);
}

// Writes `text` as a comment into `out`, which holds at least comment_size(text)
// characters, and returns how many it wrote.
// Throws: `invalid_argument` when `out` is shorter; nothing is written then.
inline std::size_t format_comment(std::string_view text, std::span<char> out) {
  if (comment_size(text) > out.size())
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  return event_detail::put_lines(":", text, out.data());
}

// The characters of a `retry:` line for `ms` (at most retry_size_max).
inline constexpr std::size_t retry_size_max = 6 + 10 + 1; // "retry:", a uint32's digits, LF

// Writes `retry:<ms>` and LF into `out` (at least retry_size_max characters) and returns
// how many it wrote.
// Throws: `invalid_argument` when `out` is shorter than retry_size_max.
inline std::size_t format_retry(std::uint32_t ms, std::span<char> out) {
  if (out.size() < retry_size_max)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  char digits[10];
  std::size_t count = 0;
  do {
    digits[count++] = static_cast<char>('0' + ms % 10);
    ms /= 10;
  } while (ms != 0);
  std::size_t written = 0;
  for (const char c : std::string_view("retry:"))
    out[written++] = c;
  while (count != 0)
    out[written++] = digits[--count];
  out[written++] = '\n';
  return written;
}

} // namespace vtr::web
