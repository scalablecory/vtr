// The answering side of server.hpp's server_connection: a response's HEADERS (its fields
// from the handler, the prepared sets and the host's), its body queued and written as DATA
// (with the buffers past the response buffer, http::response_more), and the stream's end.
// Part of server.hpp, which includes it after server_impl.hpp; included first, it includes
// server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

namespace detail {
// Appends the fields of `lines` (an HTTP/1.1 field block: "Name: value" lines, each ending
// CR LF, as a prepared set's image) to `out` from `count`; false when a line has no colon
// or `count` would pass `limit` (the fields up to there stay appended).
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

// Writes a response's HEADERS and, when it has content, queues its body. Without `rs` it
// is an error answer: no content.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::answer(std::uint32_t id,
                                                                 std::uint16_t status,
                                                                 stream_ctx* c, bool head_request,
                                                                 response* rs,
                                                                 vtr::lease* body) noexcept {
  c->answered = true;
  if constexpr (streamed)
    if (told_.ends != time::instant{} && streams_out(*c)) [[unlikely]]
      told_.ends = t_->now() + cfg_->write_timeout; // as for any head (take_head)
  http::retained fwd;
  std::span<const std::byte> content;
  const bool no_content = status < 200 || status == 204 || status == 304;
  std::uint64_t length = 0;
  if (rs) {
    fwd = rs->take_forwarded();
    content = fwd ? fwd.bytes() : body->bytes();
    // The buffers past the response buffer follow it (a forward dropped them).
    length = content.size() + (fwd ? 0 : rs->more().size(http::response_more::part::body));
  }
  // A response without content ends with its head (RFC 9110 6.4.1): mirrored in http3's
  // `src/response.cpp` (respond_head's `no_content`): change both.
  const bool end = no_content || length == 0 || head_request;
  if (!write_head(id, status, c, rs, &length, end))
    return;
  if (end) {
    response_done(*c);
    return;
  }
  if (fwd) {
    c->fwd = std::move(fwd);
  } else {
    c->resp = std::move(*body);
    if (rs->more().holds()) [[unlikely]]
      c->more = std::move(rs->more()); // its buffers, and the fields write_head read
  }
  c_->set_pending(id, length, true);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
template <class R>
bool server_connection<Stream, Timers, Handler, Storage>::write_head(
    std::uint32_t id, std::uint16_t status, stream_ctx* c, R* rs,
    const std::uint64_t* content_length, bool end) noexcept {
  const bool no_content = status < 200 || status == 204 || status == 304;
  // :status is exactly three digits (RFC 9113 8.3.2, RFC 9110 15): written in place.
  char digits[3] = {static_cast<char>('0' + status / 100),
                    static_cast<char>('0' + status / 10 % 10),
                    static_cast<char>('0' + status % 10)};
  char length[charconv::max_integer_chars<std::uint64_t>];
  const std::size_t length_size =
      content_length != nullptr ? charconv::format_integer(*content_length, length) : 0;
  // Fields: an HTTP/1.1 prepared set's lines, content-type, server, date, always_fields,
  // content-length, the added ones. (An HPACK prepared set goes as it is, before them.)
  http::field f[64];
  std::size_t count = 0;
  const http::field status_field{":status", std::string_view(digits, 3)};
  std::span<const http::field> pseudo(&status_field, 1);
  std::span<const std::byte> prepared;
  std::uint8_t has = 0;
  bool overflow = false;
  if (rs) {
    const http::prepared_view& h1p = rs->h1_prepared();
    // An HTTP/1.1 head the handler lists (http::head_list) goes as its HPACK image.
    prepared_view h2p = rs->h2_prepared();
    if constexpr (!std::is_same_v<http::heads_of_t<Handler>, http::head_list<>>)
      if (h2p.empty() && !h1p.empty())
        h2p = block_for(h1p, head_pairs<http::heads_of_t<Handler>>::table);
    if (!h2p.empty()) {
      has = h2p.flags;
      prepared = h2p.image;
      if (h2p.status != 0) {
        if (h2p.status == status)
          pseudo = {};
        else
          prepared = prepared.subspan(h2p.status_bytes);
      }
    } else if (!h1p.empty()) {
      has = h1p.flags;
      std::string_view lines = h1p.image;
      if (h1p.status != 0)
        lines = lines.substr(lines.find("\r\n") + 2); // the status line
      overflow = !detail::split_lines(lines, f, count, 32);
    }
  }
  if (!no_content && rs && !(has & http::has_content_type))
    f[count++] = {"content-type", rs->content_type};
  if (!(has & http::has_server) && !cfg_->server_name.empty())
    f[count++] = {"server", cfg_->server_name};
  char date[29];
  if constexpr (http::dated_handler<Handler>) {
    const std::string_view dated = http::date_field(*h_, date);
    if (!dated.empty())
      f[count++] = {"date", dated};
  }
  // The host's fields (decision 0108 item 17: http::fielded_handler), on error answers too;
  // at most 56 leaves room for content-length; the added fields follow, in a larger table
  // when they do not fit this one.
  if constexpr (http::fielded_handler<Handler>) {
    const http::prepared_view set = h_->always_fields();
    if (!set.empty() && !detail::split_lines(set.image, f, count, 56))
      overflow = true;
  }
  if (!no_content && content_length != nullptr)
    f[count++] = {"content-length", std::string_view(length, length_size)};
  http::field* table = f;
  if (rs) {
    const std::span<const http::field> added = rs->added();
    if (added.size() > std::size(f) - count) [[unlikely]] {
      // More than the stack's table holds: a table of the response's own (response_more).
      const std::size_t entries = count + added.size();
      void* at = rs->more().scratch(entries * sizeof(http::field), alignof(http::field));
      if (at == nullptr) {
        overflow = true;
      } else {
        table = static_cast<http::field*>(at);
        for (std::size_t i = 0; i < count; ++i)
          ::new (table + i) http::field{f[i]};
      }
    }
    if (!overflow)
      for (const http::field& x : added)
        ::new (table + count++) http::field{x};
  }
  header_list hl{pseudo, prepared, {table, count}};
  if (overflow || c_->headers_bound(hl) > response_room) {
    ++stats_->oversized_heads;
    answer(id, 500, c);
    return false;
  }
  auto w = c_->write_headers(id, hl, end, out_.spare());
  if (!w) {
    if (w.error() == send_error::invalid_field && rs) {
      // A field HTTP/2 cannot carry (a connection-specific one, a value with surrounding
      // whitespace): answered 500 instead, without the handler's fields.
      ++stats_->oversized_heads;
      answer(id, 500, c);
      return false;
    }
    c_->reset(id, error_code::internal_error);
    c->request_done = true; // reset: nothing more comes
    response_done(*c);
    return false;
  }
  out_.commit(static_cast<std::uint32_t>(*w));
  ++stats_->responses;
  return true;
}

// The response ended: a request still sending is told to stop (RFC 9113 8.1).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::response_done(stream_ctx& c) noexcept {
  hurry();
  const std::uint32_t id = c.id;
  if (!c.request_done && c_->find(id))
    c_->reset(id, error_code::no_error);
  if constexpr (tasked) {
    if (c.run.task) { // a streaming handler still running: released when it ends
      c.sent = wake_.outlived = true;
      c.request_done = true;
      c.resp.reset(); // sent: the slot may be held until the connection has closed
      c.more.reset(); // its trailers (only a handler that has returned forwards a body)
      mark(c);
      return;
    }
  }
  release(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::fill_output() noexcept {
  const std::size_t control = c_->write_control(out_.spare());
  out_.commit(static_cast<std::uint32_t>(control));
  if (control != 0)
    hurry();
  for (;;) {
    const std::uint32_t id = c_->next_stream();
    if (id == 0)
      break;
    data_written data;
    stream_ctx* at = ctx(id);
    if (!at) {
      c_->set_pending(id, 0, false);
      continue;
    }
    if constexpr (roomy)
      next_piece(*at);
    if (at->more.holds()) [[unlikely]] { // more buffers, or trailers, past `resp`
      data = write_more(*at);
    } else {
      const std::span<const std::byte> rest = at->fwd
                                                  ? at->fwd.bytes().subspan(at->fwd_sent)
                                                  : std::span<const std::byte>(at->resp.bytes());
      data = c_->write_data(id, rest, ends_after(*at), out_.spare());
    }
    if (data.written == 0 && !data.ended) { // no room until the flush
      left_ = true;
      break;
    }
    if constexpr (tells_windows) {
      static_assert(noexcept(h_->window_waited(id)), "window_waited is noexcept");
      if (at->window_until != time::instant{})
        h_->window_waited(id); // its wait, told by arm_windows, ends
    }
    at->window_until = {}; // it sent: a wait for window starts again (arm_windows)
    out_.commit(static_cast<std::uint32_t>(data.written));
    if (at->fwd)
      at->fwd_sent += data.taken;
    else
      at->resp.trim_front(static_cast<std::uint32_t>(data.taken));
    if constexpr (roomy)
      next_piece(*at); // the sent one's buffer goes back now
    if (data.ended) {
      response_done(*at);
      continue;
    }
    look_behind(*at);
  }
  out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
  if (out_.tailroom() < 64 && c_->wants_control()) [[unlikely]]
    left_ = true;
}

// DATA of the stream went. When `resp` went whole and the writer has more behind it, the next turn
// takes that, and what the windows let go then is on its way already for the write in between.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::look_behind(stream_ctx& c) noexcept {
  if constexpr (streamed) {
    if (c.resp.size() != 0)
      return;
    c.resp.reset(); // a stream that waits for its next event holds no buffer
    if (!c.body.held && !c.body.posting)
      return;
    mark(c);
    const stream_slot* s = c_->find(c.id);
    if (s != nullptr && s->send_window > 0 && c_->connection_send_window() > 0)
      left_ = true;
  }
}

// A response that holds more than its buffer (fill_output writes the result as write_data's;
// a forwarded body holds no more: answer drops it). `resp` is refilled from the next
// buffer once empty. Before its last buffer, `resp` as DATA; then, with no trailers, `rest`
// as DATA with END_STREAM; with trailers, `rest` without it, and once the body is out the
// trailers in one HEADERS frame with END_STREAM (RFC 9113 8.1), or nothing until out_ is
// flushed. A section over response_room, or one write_headers refuses (a field HTTP/2
// cannot carry), resets the stream instead (INTERNAL_ERROR, counted in oversized_heads;
// ended, nothing written): its body is out, so no status can answer it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
data_written
server_connection<Stream, Timers, Handler, Storage>::write_more(stream_ctx& c) noexcept {
  if (c.resp.size() == 0) // the next buffer
    c.resp = c.more.take(http::response_more::part::body);
  const std::span<const std::byte> rest = c.resp.bytes();
  // END_STREAM goes with the last of the response's buffers, or with its trailers.
  const bool last = ends_after(c) && c.more.size(http::response_more::part::body) == 0;
  const header_list hl{{},
                       {},
                       last ? c.more.fields(http::response_more::list::trailers)
                            : std::span<const http::field>{}};
  if (hl.fields.empty() || !rest.empty())
    return c_->write_data(c.id, rest, last && hl.fields.empty(), out_.spare());
  const std::size_t bound = c_->headers_bound(hl);
  if (bound <= response_room) {
    if (out_.tailroom() < bound)
      return {};
    if (auto w = c_->write_headers(c.id, hl, true, out_.spare()))
      return {.taken = 0, .written = *w, .ended = true};
  }
  ++stats_->oversized_heads;
  c_->reset(c.id, error_code::internal_error);
  c.request_done = true; // reset: nothing more comes
  return {.taken = 0, .written = 0, .ended = true};
}

// The origin's rules are alt_svc_handler's. The connection's SETTINGS went out before any
// request was received (run writes it before its first read), so the frame comes after it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::announce(
    std::string_view authority) noexcept {
  if (announced_)
    return;
  const std::string_view value = h_->alt_svc();
  if (value.empty())
    return;
  if (authority.ends_with(":443"))
    authority.remove_suffix(4);
  if (authority.empty() || authority.size() > max_altsvc_authority)
    return;
  constexpr std::string_view scheme = "https://";
  char origin[scheme.size() + max_altsvc_authority];
  std::size_t n = 0;
  for (char c : scheme)
    origin[n++] = c;
  for (char c : authority) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
    else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
               c == '_' || c == '~' || c == ':' || c == '[' || c == ']'))
      return;
    origin[n++] = c;
  }
  const std::size_t payload = 2 + n + value.size();
  if (payload > c_->peer_max_frame_size() ||
      out_.tailroom() < frame_header_size + payload + response_room + 64)
    return; // a later request may find the room
  out_.commit(static_cast<std::uint32_t>(write_altsvc(out_.spare().data(), 0, {origin, n}, value)));
  announced_ = true;
}

} // namespace vtr::http2
