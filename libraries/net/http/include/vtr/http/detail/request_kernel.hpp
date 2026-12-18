// request_kernel's body (request_parser.hpp holds its contract): run() and one step per
// state.
#pragma once

#include <string_view>
#include <type_traits>
#include <vtr/http/request_parser.hpp>

namespace vtr::http {
namespace detail {

using not_tchar = parse::outside<tchars.t>;

// Whether `c` may be byte `at` of `HTTP/` DIGIT `.` DIGIT CR LF (RFC 9112 2.3).
constexpr bool version_byte(std::size_t at, char c) noexcept {
  if (at == 5 || at == 7)
    return c >= '0' && c <= '9';
  return c == "HTTP/0.0\r\n"[at];
}

inline constexpr std::size_t version_bytes = 10;

} // namespace detail

template <class It, class End, request_sink Sink>
parse::status request_kernel::run(It& pos, End end, Sink& sink) {
  if (state_ == state::done)
    return parse::status::done;
  if (state_ == state::failed)
    return parse::status::failed;
  const It base = pos;
  for (;;) {
    step next = step::yield;
    if (!parse::yield_now(pos)) {
      switch (state_) {
      case state::lead:
        next = lead(pos, end);
        break;
      case state::method:
        next = request_token<detail::not_tchar, pending_line::method>(pos, end, sink);
        break;
      case state::target:
        next = request_token<parse::not_visible, pending_line::target>(pos, end, sink);
        break;
      case state::version:
        next = version(pos, end, sink, base);
        break;
      case state::line_start:
        next = line_start(pos, end);
        break;
      case state::name:
        next = name(pos, end, sink);
        break;
      case state::value:
        next = value(pos, end, sink);
        break;
      case state::skip:
        next = skip(pos, end, base);
        break;
      case state::done:
      case state::failed:
        next = step::failed;
        break;
      }
    }
    if (next == step::go)
      continue;
    seen_ += parse::distance(base, pos);
    switch (next) {
    case step::wait:
      return parse::status::need_more;
    case step::pause:
      return pause(pos, end);
    case step::head_end:
      return end_of_head(sink);
    case step::yield:
      return parse::status::yielded;
    case step::go:
    case step::failed:
      break;
    }
    return parse::status::failed;
  }
}

// RFC 9112 2.2: empty lines before the request line are ignored, at most four.
template <class It, class End>
request_kernel::step request_kernel::lead(It& pos, End end) noexcept {
  if (!parse::available(pos, end, 1) || (*pos == '\r' && !parse::available(pos, end, 2)))
    return step::wait;
  if (*pos == '\r' && parse::peek(pos, 1) == '\n') {
    ++pos;
    ++pos;
    lead_ += 2;
    if (lead_ > 8) {
      refuse({400, "leading empty lines"});
      return step::failed;
    }
    return step::go;
  }
  state_ = state::method;
  return step::go;
}

// The method (a token) or the request target (VCHARs), each ended by SP. A bad byte is
// "malformed request line" unless a space follows it in the line (the skip state decides).
template <class Class, request_kernel::pending_line Which, class It, class End, class Sink>
request_kernel::step request_kernel::request_token(It& pos, End end, Sink& sink) {
  constexpr bool is_method = Which == pending_line::method;
  const It start = pos;
  pos = parse::find<Class>(pos, end);
  const std::size_t count = parse::distance(start, pos);
  token_ += count;
  const bool spaced = !(pos == end) && *pos == ' ';
  if (pos == end || (spaced && token_ != 0)) {
    const bool last = !(pos == end);
    if (count == 0 && !last)
      return step::pause;
    const std::span<const char> piece = parse::span_of(start, pos);
    const refusal r = is_method ? sink.method(piece, last) : sink.target(piece, last);
    if (!last && !r)
      return step::pause;
    if (last) {
      ++pos;
      token_ = 0;
    }
    if (r)
      defer(r, 0);
    else if (last)
      state_ = is_method ? state::target : state::version;
    return step::go;
  }
  defer({400, "malformed request line", refusal::stage::request_line}, 0);
  if (!spaced)
    line_ = Which;
  return step::go;
}

// HTTP-version CR LF, decided over its 10 bytes once they are all here.
template <class It, class End, class Sink>
request_kernel::step request_kernel::version(It& pos, End end, Sink& sink, const It& base) {
  char text[detail::version_bytes];
  It at = pos;
  std::size_t have = 0;
  for (; have < detail::version_bytes && !(at == end); ++have, ++at) {
    text[have] = *at;
    if (!detail::version_byte(have, text[have]))
      break;
  }
  if (have == detail::version_bytes) {
    line_end_ = seen_ + parse::distance(base, pos) - lead_ + 8;
    pos = at;
    const refusal r =
        sink.version(static_cast<unsigned>(text[5] - '0'), static_cast<unsigned>(text[7] - '0'));
    if (r) {
      defer(r, 2);
    } else {
      state_ = state::line_start;
      if constexpr (std::is_pointer_v<It> && std::is_pointer_v<End>)
        sink.fields_ahead(static_cast<std::size_t>(end - pos));
    }
    return step::go;
  }
  if (at == end) // every byte so far could begin a version
    return step::pause;
  defer({400, "malformed HTTP version", refusal::stage::request_line}, 0);
  return step::go;
}

// A field line, or the empty line that ends the head.
template <class It, class End>
request_kernel::step request_kernel::line_start(It& pos, End end) noexcept {
  if (!parse::available(pos, end, 1) || (*pos == '\r' && !parse::available(pos, end, 2)))
    return step::pause;
  if (*pos == '\r') {
    if (parse::peek(pos, 1) == '\n') {
      ++pos;
      ++pos;
      return step::head_end;
    }
    defer({400, "malformed field line", refusal::stage::field}, 2);
    return step::go;
  }
  if (*pos == ' ' || *pos == '\t') {
    defer({400, "obsolete line folding", refusal::stage::field}, 2);
    return step::go;
  }
  state_ = state::name;
  token_ = 0;
  return step::go;
}

// field-name = token, then ":" with no whitespace before it.
template <class It, class End, class Sink>
request_kernel::step request_kernel::name(It& pos, End end, Sink& sink) {
  const It start = pos;
  pos = parse::find<detail::not_tchar>(pos, end);
  const std::size_t count = parse::distance(start, pos);
  token_ += count;
  const bool cr = !(pos == end) && *pos == '\r';
  if (pos == end || (cr && !parse::available(pos, end, 2))) {
    if (count != 0)
      if (const refusal r = sink.name(parse::span_of(start, pos), false)) {
        defer(r, 0);
        return step::go;
      }
    return step::pause;
  }
  if (token_ == 0) {
    defer({400, "malformed field line", refusal::stage::field}, 0);
    return step::go;
  }
  if (*pos == ':') {
    const refusal r = sink.name(parse::span_of(start, pos), true);
    ++pos;
    if (r)
      defer(r, 0);
    else
      state_ = state::value;
    return step::go;
  }
  // A CR LF ends the line with no colon in it; any other byte is in the name.
  defer({400, cr && parse::peek(pos, 1) == '\n' ? "malformed field line" : "invalid field name",
         refusal::stage::field},
        0);
  return step::go;
}

// field-value with its whitespace, then CR LF.
template <class It, class End, class Sink>
request_kernel::step request_kernel::value(It& pos, End end, Sink& sink) {
  const It start = pos;
  pos = parse::find<parse::not_field_value>(pos, end);
  const bool cr = !(pos == end) && *pos == '\r';
  if (pos == end || (cr && !parse::available(pos, end, 2))) {
    if (parse::distance(start, pos) != 0)
      if (const refusal r = sink.value(parse::span_of(start, pos), false)) {
        defer(r, 0);
        return step::go;
      }
    return step::pause;
  }
  if (cr && parse::peek(pos, 1) == '\n') {
    const refusal r = sink.value(parse::span_of(start, pos), true);
    ++pos;
    ++pos;
    ++lines_;
    if (r)
      defer(r, 2);
    else
      state_ = state::line_start;
    return step::go;
  }
  defer({400, "invalid field value", refusal::stage::field}, 0);
  return step::go;
}

// After an error: finds the head's end (CR LF CR LF), its first CR LF, its line feeds, and
// whether a space follows a bad byte in the request line, one byte at a time.
template <class It, class End>
request_kernel::step request_kernel::skip(It& pos, End end, const It& base) noexcept {
  while (!(pos == end)) {
    const char c = *pos;
    if (c == '\r') {
      matched_ = matched_ == 2 ? 3 : 1;
    } else if (c == '\n') {
      ++lines_;
      if (matched_ == 3) {
        ++pos;
        return step::head_end;
      }
      if (matched_ == 1 && line_end_ == SIZE_MAX) {
        line_end_ = seen_ + parse::distance(base, pos) - lead_ - 1;
        line_ = pending_line::none; // the line ended before a space: "malformed"
      }
      matched_ = matched_ == 1 ? 2 : 0;
    } else {
      if (c == ' ' && line_ != pending_line::none) {
        error_.reason = line_ == pending_line::method ? "invalid method" : "invalid request target";
        line_ = pending_line::none;
      }
      matched_ = 0;
    }
    ++pos;
    if (parse::yield_now(pos))
      return step::yield;
  }
  return step::pause;
}

// The bytes before `pos` are decided and the rest wait: a head that already passed
// max_head without ending is refused now, however it was cut.
template <class It, class End>
parse::status request_kernel::pause(const It& pos, End end) noexcept {
  if (head_bytes() + parse::distance(pos, end) > max_head_)
    return too_large();
  return parse::status::need_more;
}

template <class Sink>
parse::status request_kernel::end_of_head(Sink& sink) {
  if (head_bytes() > max_head_)
    return too_large();
  if (error_ && error_.at == refusal::stage::request_line)
    return refuse(error_);
  const std::size_t lines = skipped_ ? lines_ - 1 : lines_; // the empty line's LF is no field
  if (!sink.entries_fit(lines, head_bytes()))
    return refuse({431, "request header fields too large", refusal::stage::entries});
  if (error_)
    return refuse(error_);
  if (const refusal r = sink.finish())
    return refuse(r);
  state_ = state::done;
  return parse::status::done;
}

inline parse::status request_kernel::refuse(refusal r) noexcept {
  error_ = r;
  state_ = state::failed;
  return parse::status::failed;
}

// RFC 9112 3: a request line longer than the head's budget is a target longer than we
// parse (414); otherwise the fields are too large (431).
inline parse::status request_kernel::too_large() noexcept {
  if (line_end_ == SIZE_MAX || line_end_ >= max_head_)
    return refuse({414, "request target too long"});
  return refuse({431, "request head too large"});
}

// Records `r` if it is the first error and enters the skip state, which has matched
// `matched` bytes of CR LF CR LF before `pos` (2 at the start of a line). lines_ keeps the
// field lines ended so far; the skip adds its line feeds.
inline void request_kernel::defer(refusal r, std::uint8_t matched) noexcept {
  if (!error_)
    error_ = r;
  skipped_ = true;
  matched_ = matched;
  state_ = state::skip;
}

} // namespace vtr::http
