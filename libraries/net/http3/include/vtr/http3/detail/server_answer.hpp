// server.hpp's answers: a refusal, a buffered response, the head of any response, and what a
// handler that threw is answered with. Part of server.hpp, which includes it at its end; included
// first, it includes server.hpp.
#pragma once

#include <vtr/http3/server.hpp> // IWYU pragma: keep

#include <vtr/core/bad_alloc.hpp>

namespace vtr::http3 {

namespace detail {
// Appends the fields of `lines` (an HTTP/1.1 field block: "Name: value" lines, each ending
// CR LF, as a prepared set's image) to `out` from `count`; false when a line has no colon
// or `count` would pass `limit` (the fields up to there stay appended). Mirrored in
// `libraries/net/http2/include/vtr/http2/detail/server_answer.hpp`: change both.
inline bool split_lines(std::string_view lines, http::field* out, std::size_t& count,
                        std::size_t limit) noexcept {
  while (!lines.empty()) {
    const std::size_t end = lines.find("\r\n");
    const std::string_view line = lines.substr(0, end);
    lines = end == std::string_view::npos ? std::string_view{} : lines.substr(end + 2);
    const std::size_t colon = line.find(':');
    if (count == limit || colon == std::string_view::npos)
      return false;
    std::string_view value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
      value.remove_prefix(1);
    out[count++] = {line.substr(0, colon), value};
  }
  return true;
}
} // namespace detail

// The bare status and the stream's end, or a reset when that can't go either. In steps, not with
// respond(), which releases the request: its handler may still run, and has the head and the arena
// until release(), which only the request's own end calls here.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::refuse(session& s, quic::stream_id id,
                                                     std::uint16_t status) noexcept {
  if (!s.h3.respond_head(id, status, {}, 0, true))
    s.h3.reset(id, error_code::internal_error);
  wake(s);
}

// A refusal of a request no run serves, which ends with it.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::refuse_unserved(session& s, quic::stream_id id,
                                                              std::uint16_t status) noexcept {
  refuse(s, id, status);
  s.h3.release(id);
}

// Sends a buffered response: its head, then its body (the response buffer, the buffers past
// it, or the forwarded body), a DATA frame each. A head or body the heap refuses resets the
// stream (H3_INTERNAL_ERROR); one with more fields than a head holds, or an invalid status,
// is answered 500.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::answer(session& s, quic::stream_id id, response& rs,
                                                     vtr::lease& rb) noexcept {
  wake(s);
  if (!rs.valid_status()) {
    ++stats_->invalid_status;
    return refuse(s, id, 500);
  }
  http::retained forwarded = rs.take_forwarded();
  const std::uint64_t length =
      forwarded ? forwarded.size() : rb.size() + rs.more().size(http::response_more::part::body);
  if (const std::uint16_t refused = send_head(s, id, rs, rs.h1_prepared(), length, length == 0);
      refused != 0)
    return refuse(s, id, refused);
  // A response without content (HEAD, 1xx, 204, 304: respond_head's predicate, as http2's
  // server_connection::answer) ended with its head; the handler's body is dropped.
  if (length == 0 || s.h3.response_ended(id))
    return;
  bool ok = true;
  if (forwarded) {
    ok = s.h3.respond_data(id, forwarded.bytes(), true);
  } else {
    bool last = rs.more().size(http::response_more::part::body) == 0;
    ok = s.h3.respond_data(id, rb.bytes(), last);
    while (ok && !last) {
      const vtr::lease piece = rs.more().take(http::response_more::part::body);
      last = rs.more().size(http::response_more::part::body) == 0;
      ok = s.h3.respond_data(id, piece.bytes(), last);
    }
  }
  if (!ok)
    s.h3.reset(id, error_code::internal_error);
}

// The head of a response (the header comment's fields) with `length` as content-length
// (server_connection::unknown_length: none). 0, or what the caller answers instead, now or when
// the handler has returned, since it did not go: 500 for too many fields, 503 when the heap refused
// or the client takes no section of its length.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Fields>
std::uint16_t server<Socket, Timers, Handler, Frames>::send_head(
    session& s, quic::stream_id id, const Fields& rs, const http::prepared_view& prepared,
    std::uint64_t length, bool end, io::write_level level) noexcept {
  http::field f[64];
  std::size_t count = 0;
  std::uint8_t has = 0;
  bool overflow = false;
  if (!prepared.empty()) {
    has = prepared.flags;
    std::string_view lines = prepared.image;
    if (prepared.status != 0)
      lines = lines.substr(lines.find("\r\n") + 2); // the status line
    overflow = !detail::split_lines(lines, f, count, 32);
  }
  if (!rs.without_content() && !(has & http::has_content_type))
    f[count++] = {"content-type", rs.content_type};
  if (!(has & http::has_server) && !cfg_->server_name.empty())
    f[count++] = {"server", cfg_->server_name};
  char date[29];
  if constexpr (http::dated_handler<Handler>) {
    const std::string_view dated = http::date_field(*h_, date);
    if (!dated.empty())
      f[count++] = {"date", dated};
  }
  if constexpr (http::fielded_handler<Handler>) {
    const http::prepared_view set = h_->always_fields();
    if (!set.empty() && !detail::split_lines(set.image, f, count, 56))
      overflow = true;
  }
  const std::span<const http::field> added = rs.added();
  if (added.size() > std::size(f) - count)
    overflow = true;
  for (std::size_t i = 0; !overflow && i < added.size(); ++i)
    f[count++] = added[i];
  if (overflow) {
    ++stats_->oversized_heads;
    return 500;
  }
  if (!s.h3.respond_head(id, rs.status, {f, count}, length, end, level))
    return 503;
  ++stats_->responses;
  wake(s);
  return 0;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::handler_failed(whose request,
                                                             const http::request_head& head,
                                                             const std::exception* what) noexcept {
  // Mirrored in libraries/net/http2/include/vtr/http2/detail/server_impl.hpp's
  // handler_failed: change both.
  vtr::end_on_bad_alloc(what);
  ++stats_->handler_failures;
  if constexpr (requires(one& h) { h.on_failure(head, what); }) {
    static_assert(noexcept(handler_of(request).on_failure(head, what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    handler_of(request).on_failure(head, what);
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::handler_failed(whose request,
                                                             const http::request_head& head,
                                                             const std::exception* what,
                                                             response& rs,
                                                             vtr::lease& rb) noexcept {
  handler_failed(request, head, what);
  (void)rb;
  rs.discard(); // a bare 500, unless failure_response answers
  if constexpr (requires(one& h) { h.failure_response(head, what, rs); }) {
    static_assert(noexcept(handler_of(request).failure_response(head, what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    handler_of(request).failure_response(head, what, rs);
  }
}

} // namespace vtr::http3
