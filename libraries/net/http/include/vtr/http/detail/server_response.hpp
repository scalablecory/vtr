// The response side of a connection (http::connection's response_stream, head formatting,
// sends and graceful close). Part of server.hpp, which includes it after the class;
// included first, it includes server.hpp.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

// How long one send may take: write_timeout, and server_config::cut ends it at once. The server's
// stop doesn't: what a handler says when it is told to stop is for the client to have. But all
// sends after the stop end at one time (connection_ending::begins).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::send_limit {
public:
  send_limit(connection& c, io::write_mode o) noexcept
      : by_cut_(c.cfg_->cut),
        deadline_(*c.t_, by_cut_.source(),
                  c.ending_.begins(o, c.t_->now(), c.cfg_->write_timeout, c.stop_.requested())) {
    if (c.ending_.over(c.t_->now()))
      by_cut_.source().request_cancel();
  }
  send_limit(const send_limit&) = delete;
  send_limit& operator=(const send_limit&) = delete;
  io::cancel_token token() noexcept { return by_cut_.token(); }

  // The server's stop, as the connection hears it.
  static void stopped(io::cancel_registration* self) noexcept {
    connection& c = *static_cast<connection*>(self);
    c.ending_.stopped(c.t_->now(), c.cfg_->write_timeout);
  }

private:
  io::linked_cancel_source by_cut_;
  typename Timers::deadline deadline_;
};

// That a send is under way, until it ends or its frame is refused. An object of its own beside the
// limit: nothing keeps its address, so an optimized frame has no room for it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::under_way {
public:
  explicit under_way(connection& c) noexcept : c_(c) { c_.ending_.sending(true); }
  under_way(const under_way&) = delete;
  under_way& operator=(const under_way&) = delete;
  ~under_way() { c_.ending_.sending(false); }

private:
  connection& c_;
};

// The response of a streaming handler. Set status, content_type, fields and optionally
// content_length before the first write; the head goes out with the first flush. Writes
// are coalesced into response buffers and each full buffer is sent before write returns
// (backpressure). Without a declared length the body is chunked (HTTP/1.1) or delimited
// by close (HTTP/1.0); a response finished before anything was flushed gets a
// Content-Length instead. finish() is called for the handler if it returns without.
// A write returning false means the connection failed: stop writing.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::response_stream : public response_fields {
public:
  static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
  // Trailers held in the object itself: a fast-path size, not a limit (past it, all are in
  // the response's response_more).
  static constexpr unsigned inline_trailers = 4;
  std::uint64_t content_length = unknown_length;

  // A trailer field sent after a chunked body, and dropped if the body turns out not to be
  // chunked; refused as add_field refuses (and when the memory past inline_trailers
  // refuses). Name and value are borrowed until finish() returns: a handler that does not
  // call finish() must pass storage that outlives it (literals). The trailer section goes
  // in one response buffer with the last chunk: one longer than a buffer fails the
  // response at finish().
  bool add_trailer(std::string_view name, std::string_view value) noexcept {
    if (!valid_field(name, value) || detail::owned_by_connection(name, prepared_for::response, 0))
      return false;
    if (trailer_count_ < inline_trailers) [[likely]] {
      trailers_[trailer_count_++] = {name, value};
      return true;
    }
    if (!more_.add(response_more::list::trailers, {trailers_, trailer_count_}, {name, value}))
      return false;
    ++trailer_count_;
    return true;
  }
  // For http::room_stream: whether this response gives rooms (room_response does). Who asks
  // without having said that the handler takes them would hear "no" in silence, so the question
  // doesn't compile then. Mirrored in http2's detail/server_stream.hpp: change both.
  static consteval bool gives_rooms() noexcept {
    static_assert(
        roomy || requires { Handler::takes_rooms; },
        "http::room_stream asked of a response whose handler doesn't say that it takes "
        "rooms: let the other stream() take `http::plain_stream auto& out`, or say "
        "`static constexpr bool takes_rooms = true;` in the handler (vtr/http/room.hpp)");
    return roomy;
  }
  template <bool Given = false>
  room send_room() {
    static_assert(Given, "send_room(): the handler's stream() says that it takes rooms: "
                         "`http::room_stream auto& out` (vtr/http/room.hpp)");
    return {};
  }
  vtr::task<bool> write(std::string_view s) {
    co_return co_await write(std::span(reinterpret_cast<const std::byte*>(s.data()), s.size()));
  }
  vtr::task<bool> write(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    co_return co_await copy_in(data);
  }
  // Any of the writes with a level of its own (the others are io::more: more of this response
  // comes). io::write sends what is buffered with it, io::flush does what flush() does. The
  // end is finish(): `| io::end` does not compile. Mirrored in http2's and http3's
  // detail/server_stream.hpp: change all three.
  template <class Bytes>
  vtr::task<bool> write(Bytes bytes, io::write_level level) {
    if (!co_await write(std::move(bytes)))
      co_return false;
    if (level == io::more)
      co_return true;
    co_return co_await send_pending(level);
  }
  // Sends an owned buffer as the next piece of the body, without copying it when it has
  // room for chunk framing (18 bytes of headroom, 2 of tailroom).
  vtr::task<bool> write(vtr::lease l) {
    if (!admit(l.size()))
      co_return false;
    co_return co_await write_lease(std::move(l));
  }
  // Sends borrowed bytes: the caller's memory must stay valid until this returns, and is
  // not copied into a response buffer when the bytes do not fit one (what fits is
  // copied, as write(span) does). What is buffered, and the head, go first. A chunked
  // body frames them with two small sends around them.
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    co_return co_await send_from(data);
  }
  // Gives up on the response: nothing more is sent (a chunked body gets no last chunk,
  // a declared length stays unmet; what is still buffered, the head among it if it has
  // not gone yet, is dropped) and the connection closes, with a reset when only the close ends
  // the body (HTTP/1.0), so the client sees the body cut short, or no response at all, never a
  // complete one. For a handler whose source failed midway.
  void abort() noexcept {
    finished_ = true;
    failed_ = true;
    keep_ = false;
    pending_ = {};
  }

private:
  // Every write passes here first: bytes beyond a declared length are refused before
  // any of them is sent, failing the response (the connection closes), since sending
  // them would put them where the client reads the next response.
  bool admit(std::size_t n) noexcept {
    if (failed_)
      return false;
    if (content_length != unknown_length &&
        (accepted_ > content_length || n > content_length - accepted_))
      return fail();
    accepted_ += n;
    return true;
  }
  vtr::task<bool> copy_in(std::span<const std::byte> data) {
    while (!data.empty()) {
      if (failed_)
        co_return false;
      if (!ensure_buffer())
        co_return fail();
      const std::size_t room = pending_.tailroom() - chunk_tail;
      const std::size_t n = std::min(room, data.size());
      std::memcpy(pending_.append(static_cast<std::uint32_t>(n)).data(), data.data(), n);
      data = data.subspan(n);
      if (pending_.tailroom() == chunk_tail && !co_await send_pending(io::write))
        co_return false;
    }
    co_return !failed_;
  }
  vtr::task<bool> write_lease(vtr::lease l) {
    if (failed_)
      co_return false;
    if (l.size() == 0)
      co_return true;
    // The first content with nothing buffered: the head goes in front of it, in the
    // lease's own headroom when it fits, so head and content leave in one send.
    if (!head_sent_ && pending_.empty() && !head_only_ && !empty_content()) {
      if (!started_)
        start(); // with content: only picks the framing
      if (head_in_front(l)) {
        if (!co_await c_->send(std::move(l)))
          co_return fail();
        co_return true;
      }
    }
    if (!co_await send_pending(io::write))
      co_return false;
    if (!started_ || l.headroom() < chunk_head || l.tailroom() < chunk_tail)
      co_return co_await copy_in(std::span<const std::byte>(l.bytes()));
    written_ += l.size();
    if (head_only_)
      co_return true;
    if (kind_ == body_kind::chunked)
      frame_chunk(l);
    if (!co_await c_->send(std::move(l)))
      co_return fail();
    co_return true;
  }
  vtr::task<bool> send_from(std::span<const std::byte> data) {
    if (failed_)
      co_return false;
    if (data.empty())
      co_return true;
    if (!ensure_buffer())
      co_return fail();
    if (data.size() <= pending_.tailroom() - chunk_tail)
      co_return co_await copy_in(data);
    if (!co_await send_pending(io::write))
      co_return false;
    written_ += data.size();
    if (head_only_)
      co_return true;
    if (kind_ == body_kind::chunked) {
      // One send of the chunk's size line, the borrowed bytes and their CRLF
      // (io::write_all_gather: one write_gather on a stream that has it, three writes on
      // one that does not), in one response buffer, as the size line alone took before.
      // Every response buffer holds the head room, so the table always fits: there is no
      // second path that would take another buffer while holding this one (M3 review
      // M3N-11).
      static_assert(response::header_room >= io::gather::header_size + chunk_head + 2);
      vtr::lease g = resp_pool().try_acquire();
      if (g.empty() || !io::gather::begin(g))
        co_return fail();
      char line[chunk_head];
      const std::size_t n = chunk_size_line(data.size(), line);
      static constexpr char crlf[2] = {'\r', '\n'};
      if (!io::gather::add_copy(g, std::as_bytes(std::span(line, n))) ||
          !io::gather::add_borrowed(g, data) ||
          !io::gather::add_copy(g, std::as_bytes(std::span(crlf))))
        co_return fail();
      if (!co_await c_->send_gather(std::move(g)))
        co_return fail();
      co_return true;
    }
    if (!co_await c_->send_borrowed(data))
      co_return fail();
    co_return true;
  }

public:
  // Sends what is buffered (and the head, the first time) with io::flush. True: all that was
  // written is on the wire, what earlier sends gave the stream too, so the handler may compute
  // for long now. What the client's window or the network holds up goes as soon as it can.
  vtr::task<bool> flush() { return send_pending(io::flush); }
  // Sends what is buffered (and the head, the first time). With io::flush and nothing buffered an
  // empty send goes, when the stream may still keep bytes of an earlier one (TCP, to the end of
  // its turn).
  vtr::task<bool> send_pending(io::write_mode o) {
    if (failed_)
      co_return false;
    if (!head_sent_) { // (write(lease) may have started the response without sending)
      if (!ensure_buffer())
        co_return fail();
      if (!started_)
        start();
    }
    vtr::lease l = std::move(pending_);
    if (!l.empty() && !finish_head(l))
      co_return fail();
    if (l.size() == 0 && (o.level() != io::flush || !c_->ending_.may_keep()))
      co_return true;
    if (!co_await c_->send(std::move(l), o))
      co_return fail();
    co_return true;
  }
  // Ends the body (last chunk and trailers when chunked).
  vtr::task<bool> finish() {
    if (finished_)
      co_return !failed_;
    finished_ = true;
    if (failed_)
      co_return false;
    if (!started_) {
      // Nothing flushed yet: send it all with a Content-Length.
      if (content_length == unknown_length)
        content_length = pending_.empty() ? 0 : pending_.size();
      if (!ensure_buffer())
        co_return fail();
      start();
    }
    vtr::lease l = std::move(pending_);
    if (l.empty())
      l = resp_pool().try_acquire(chunk_head);
    if (l.empty() || !finish_head(l))
      co_return fail();
    if (kind_ == body_kind::chunked && !head_only_) {
      // The last chunk and trailers, in the same buffer when they fit.
      if (!append_last(l)) {
        if (l.size() && !co_await c_->send(std::move(l)))
          co_return fail();
        l = resp_pool().try_acquire();
        if (l.empty() || !append_last(l))
          co_return fail();
      }
    }
    // The response's last sends: after `l`, the buffers a failure's answer had past its own
    // (answer_with; none for HEAD). When the connection closes after them, the close goes with
    // the last (decision 0293).
    if (head_only_ && more_.holds()) [[unlikely]]
      more_.clear(response_more::part::body);
    for (;;) {
      vtr::lease after = more_.holds() ? more_.take(response_more::part::body) : vtr::lease{};
      written_ += after.size();
      const io::write_mode o = after.empty() ? connection::last_write(keep()) : io::write;
      if (l.size() && !co_await c_->send(std::move(l), o))
        co_return fail();
      if (after.empty())
        break;
      l = std::move(after);
    }
    // The declared length was not met: the connection must close. Not for HEAD: its
    // Content-Length is what GET would send (RFC 9110 9.3.2, 8.6), with no body to meet it.
    if (content_length != unknown_length && written_ != content_length && !head_only_)
      failed_ = true;
    else
      c_->ending_.whole();
    co_return !failed_;
  }
  [[nodiscard]] bool started() const noexcept { return started_; }
  [[nodiscard]] std::uint64_t written() const noexcept { return written_; }
  // Requested when the server stops, and for a mixed handler's request without a body
  // (mixed_handler) when the peer closes or resets while the handler streams: a handler
  // that waits on a source of its own awaits it with this, so it ends when its client does.
  [[nodiscard]] io::cancel_token stop() const noexcept {
    if constexpr (mixed)
      return c_->watch_.stop ? c_->watch_.stop->token() : c_->stop_;
    else
      return c_->stop_;
  }

private:
  friend class connection;
  static constexpr std::uint32_t chunk_head = 18; // 16 hex digits and CR LF
  static constexpr std::uint32_t chunk_tail = 2;
  response_stream(connection* c, bool head_only, bool http10) noexcept
      : response_fields(c->resp_pool_, c->arena_.memory()), c_(c), head_only_(head_only),
        http10_(http10) {}

  buffer_pool& resp_pool() const noexcept { return *c_->resp_pool_; }
  bool fail() noexcept {
    failed_ = true;
    return false;
  }
  bool ensure_buffer() noexcept {
    if (!pending_.empty())
      return true;
    pending_ =
        resp_pool().try_acquire(head_sent_ ? chunk_head : response::header_room + chunk_head);
    return !pending_.empty() && pending_.tailroom() > chunk_tail;
  }
  void start() noexcept {
    started_ = true;
    if (empty_content()) {
      head_only_ = true;
      kind_ = body_kind::length;
      content_length = unknown_length;
      return;
    }
    if (content_length != unknown_length)
      kind_ = body_kind::length;
    else if (http10_) {
      kind_ = body_kind::until_close;
      c_->ending_.cut_short(); // until its last byte has gone
    } else
      kind_ = body_kind::chunked;
  }
  // Frames the body in `l` as a chunk and, the first time, puts the head in front.
  bool finish_head(vtr::lease& l) noexcept {
    if (!head_sent_ && !valid_status()) {
      invalid_status_ = true;
      return false;
    }
    written_ += l.size();
    if (head_only_)
      l.clear(l.headroom());
    else if (kind_ == body_kind::chunked && l.size())
      frame_chunk(l);
    if (head_sent_)
      return true;
    head_sent_ = true;
    head_failed_ = !c_->write_head(l, *this, kind_, content_length, keep());
    return !head_failed_;
  }
  // The first content, nothing buffered: frames `l` and puts the head in front of it, in
  // its own headroom, formatting the head once (on this function's stack, not in the
  // coroutine frame). False, with `l` unchanged, when they do not fit there or the
  // status is invalid (the ordinary path then reports it).
  bool head_in_front(vtr::lease& l) noexcept {
    const bool chunked = kind_ == body_kind::chunked;
    const std::size_t frame = chunked ? chunk_head : 0;
    if (!valid_status() || l.headroom() < frame || (chunked && l.tailroom() < chunk_tail))
      return false;
    char h[response::header_room];
    const std::size_t n = c_->format_head_into(h, *this, kind_, content_length, keep());
    if (n > sizeof h || l.headroom() < n + frame)
      return false;
    written_ += l.size();
    if (chunked)
      frame_chunk(l);
    std::memcpy(l.prepend(static_cast<std::uint32_t>(n)).data(), h, n);
    head_sent_ = true;
    return true;
  }
  // A chunk's size line alone (for a chunk whose data is sent from elsewhere).
  // The chunk-size line for `size` (hex digits, CR LF) into `out`; returns its length.
  static std::size_t chunk_size_line(std::size_t size, char (&out)[chunk_head]) noexcept {
    char hex[16];
    std::size_t n = 0;
    for (std::uint64_t v = size; v || n == 0; v >>= 4)
      hex[n++] = "0123456789abcdef"[v & 15];
    for (std::size_t i = 0; i < n; ++i)
      out[i] = hex[n - 1 - i];
    out[n] = '\r';
    out[n + 1] = '\n';
    return n + 2;
  }
  static void frame_chunk(vtr::lease& l) noexcept {
    char hex[16];
    int n = 0;
    for (std::uint64_t v = l.size(); v || n == 0; v >>= 4)
      hex[n++] = "0123456789abcdef"[v & 15];
    auto p = l.prepend(static_cast<std::uint32_t>(n + 2));
    for (int i = 0; i < n; ++i)
      p[static_cast<std::size_t>(i)] = std::byte(hex[n - 1 - i]);
    p[static_cast<std::size_t>(n)] = std::byte{'\r'};
    p[static_cast<std::size_t>(n) + 1] = std::byte{'\n'};
    std::memcpy(l.append(2).data(), "\r\n", 2);
  }
  // The trailers added, in order.
  [[nodiscard]] std::span<const field> trailers() const noexcept {
    if (trailer_count_ <= inline_trailers) [[likely]]
      return {trailers_, trailer_count_};
    return more_.fields(response_more::list::trailers);
  }
  bool append_last(vtr::lease& l) noexcept {
    std::size_t need = 5;
    for (const field& t : trailers())
      need += t.name.size() + t.value.size() + 4;
    if (l.tailroom() < need)
      return false;
    auto put = [&](std::string_view s) {
      std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
    };
    put("0\r\n");
    for (const field& t : trailers()) {
      put(t.name);
      put(": ");
      put(t.value);
      put("\r\n");
    }
    put("\r\n");
    return true;
  }
  // (After the stop no connection is kept, also when a head that went before it said so.)
  [[nodiscard]] bool keep() const noexcept {
    return keep_ && !close && kind_ != body_kind::until_close && !c_->stop_.requested();
  }
  // The handler threw before the head went out (decision 0096 item 19): what it set and
  // buffered is discarded, and the response becomes 500 with an empty body and the
  // server's own fields. Nothing of it had been sent.
  void replace_with_error() noexcept {
    reset_fields(); // the trailers past inline_trailers go back with the fields
    status = 500;
    content_length = 0;
    pending_ = {};
    trailer_count_ = 0;
    written_ = accepted_ = 0;
    started_ = finished_ = failed_ = false;
  }
  // After replace_with_error: the answer a handler's failure_response wrote into `rs`, its
  // body in `buf` (header_room in front) and the buffers past it (rs.more(), moved here and
  // sent after it by finish()), goes out instead, with a Content-Length.
  void answer_with(response& rs, vtr::lease buf) noexcept {
    // (rs's buffer was moved into `buf`: its body_size() no longer counts it.)
    content_length = buf.size() + rs.more().size(response_more::part::body);
    static_cast<response_fields&>(*this) = std::move(static_cast<response_fields&>(rs));
    pending_ = std::move(buf);
  }

public:
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept {
    return c_->coroutine_frame_allocator();
  }

private:
  connection* c_;
  vtr::lease pending_;
  field trailers_[inline_trailers]{}; // the first trailers, while at most inline_trailers
  std::uint32_t trailer_count_ = 0;   // trailers added; past inline_trailers all are in more_
  std::uint64_t written_ = 0;
  std::uint64_t accepted_ = 0; // body bytes the handler has written (admit)
  body_kind kind_ = body_kind::length;
  bool keep_ = true, head_only_, http10_, started_ = false, head_sent_ = false, finished_ = false,
       failed_ = false;
  bool head_failed_ = false;    // the head did not fit: nothing went out, a 500 can still go
  bool invalid_status_ = false; // status outside 200 to 599: nothing went out, likewise
};

// Prepends the status line and fields to the body in `out`.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::write_head(vtr::lease& out,
                                                             const response_fields& rs,
                                                             body_kind kind, std::uint64_t length,
                                                             bool keep) const noexcept {
  // Built on the stack and copied in front of the body: writing straight into the
  // headroom needs the length first, and a counting pass measured no faster than the
  // copy (http README, Benchmarks).
  char h[response::header_room];
  const std::size_t n = format_head_into(h, rs, kind, length, keep);
  if (n > sizeof h || n > out.headroom())
    return false;
  std::memcpy(out.prepend(static_cast<std::uint32_t>(n)).data(), h, n);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
[[gnu::cold]] bool connection<Stream, Timers, Handler, Frames>::write_long_head(
    response_fields& rs, body_kind kind, std::uint64_t length, bool keep) const noexcept {
  response_more& more = rs.more();
  const std::size_t n = format_head_into({}, rs, kind, length, keep); // its size alone
  auto* at = static_cast<char*>(more.scratch(n, 1));
  // The second pass formats the same head (Date has a fixed width).
  return at != nullptr && format_head_into({at, n}, rs, kind, length, keep) == n &&
         more.append(response_more::part::head, std::as_bytes(std::span<const char>(at, n)));
}

// Formats the head into `h`; returns its size, larger than `h` when it did not fit (then
// `h` holds only a prefix).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
std::size_t connection<Stream, Timers, Handler, Frames>::format_head_into(
    std::span<char> h, const response_fields& rs, body_kind kind, std::uint64_t length,
    bool keep) const noexcept {
  char date[29];
  std::string_view dated;
  if constexpr (dated_handler<Handler>)
    dated = date_field(*h_, date);
  std::size_t n = 0;
  format_head(
      [&](std::string_view s) {
        if (!s.empty() && n + s.size() <= h.size()) // an empty piece may have no data
          std::memcpy(h.data() + n, s.data(), s.size());
        n += s.size();
      },
      rs, kind, length, keep, dated);
  return n;
}

// A prepared set's field lines; for a response without content, without Content-Type
// (a set prepared for any status may hold one).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
template <class Put>
void connection<Stream, Timers, Handler, Frames>::put_prepared_fields(Put& put,
                                                                      std::string_view lines,
                                                                      bool no_content) noexcept {
  if (!no_content) {
    put(lines);
    return;
  }
  while (!lines.empty()) {
    const std::size_t end = lines.find("\r\n");
    const std::string_view l = lines.substr(0, end + 2);
    if (!(l.size() > 13 && iequal(l.substr(0, 13), "Content-Type:")))
      put(l);
    lines.remove_prefix(l.size());
  }
}

// The status line and fields of a response head, as pieces handed to `put`. `date` is
// the formatted Date value, or empty for none.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
template <class Put>
void connection<Stream, Timers, Handler, Frames>::format_head(
    Put&& put, const response_fields& rs, body_kind kind, std::uint64_t length, bool keep,
    std::string_view date) const noexcept {
  auto put_num = [&](std::uint64_t v) {
    char d[charconv::max_integer_chars<std::uint64_t>];
    put(std::string_view(d, charconv::format_integer(v, d)));
  };
  const prepared_view& p = rs.prepared_;
  // A prepared response's image starts with its status line: used as it is while the
  // status is still the one it was prepared with. Content-Type comes right after the status
  // line, then Server, so a head prepared with its status and Content-Type (prepared_head)
  // is byte for byte what this writes without it.
  const std::size_t line = p.status != 0 ? detail::status_line_size(p.status) : 0;
  if (p.status != 0 && p.status == rs.status) {
    put(p.image);
  } else {
    put("HTTP/1.1 ");
    put_num(rs.status);
    put(" ");
    put(reason_phrase(rs.status));
    put("\r\n");
    put_prepared_fields(put, p.image.substr(line), rs.without_content());
  }
  // 1xx, 204 and 304 have no content to describe (RFC 9110 15.4.5: a 304 carries only the
  // listed metadata), so no Content-Type either.
  if (!rs.without_content() && !p.has(has_content_type)) {
    put("Content-Type: ");
    put(rs.content_type);
    put("\r\n");
  }
  if (!p.has(has_server)) {
    put("Server: ");
    put(cfg_->server_name);
    put("\r\n");
  }
  if (!date.empty()) {
    put("Date: ");
    put(date);
    put("\r\n");
  }
  if constexpr (fielded_handler<Handler>) // run() refused a set with Server or Content-Type
    put(h_->always_fields().image);
  if (rs.without_content()) {
    // no framing fields
  } else if (rs.status == 205) {
    put("Content-Length: 0\r\n");
  } else if (kind == body_kind::length) {
    put("Content-Length: ");
    put_num(length);
    put("\r\n");
  } else if (kind == body_kind::chunked) {
    put("Transfer-Encoding: chunked\r\n");
  }
  for (const field& f : rs.added()) {
    put(f.name);
    put(": ");
    put(f.value);
    put("\r\n");
  }
  if (!keep)
    put("Connection: close\r\n");
  put("\r\n");
}

// `o`: with io::end on a connection's last send, so the stream can send its close with the
// data (TCP: the FIN on the last segment).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::send(vtr::lease l, io::write_mode o) {
  // A held response goes first: in front of these bytes when they fit behind it, else in
  // a send of its own first (these bytes wait in held_ meanwhile). No other state: Clang
  // merges this frame into the connection's at each call site, where every byte counts
  // against the 16 KiB frame class the M1 composition provides.
  if (!held_.empty()) {
    if (held_.tailroom() >= l.size()) {
      if (l.size())
        std::memcpy(held_.append(l.size()).data(), l.bytes().data(), l.size());
      l = std::move(held_);
    } else {
      std::swap(l, held_);
    }
  }
  for (;;) {
    send_limit limit(*this, o);
    const under_way now(*this);
    // The response buffer is not needed afterwards: hand it over where the stream can
    // send it without copying (io::owned_write_stream).
    auto&& f = coroutine_frame_allocator();
    auto c = co_await io::send_owned(std::allocator_arg, f, *s_, std::move(l), limit.token(),
                                     held_.empty() ? o : io::more);
    if (!c.status.has_value())
      co_return false;
    if (held_.empty())
      co_return true;
    l = std::move(held_); // the bytes that did not fit behind the held response
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::send_held(io::write_mode o) {
  return send({}, o);
}

// Borrowed bytes: sent from the caller's memory, which must stay valid until this
// returns (the stream copies them, or sends them before completing).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool>
connection<Stream, Timers, Handler, Frames>::send_borrowed(std::span<const std::byte> data,
                                                           io::write_mode o) {
  // (Streamed responses only: nothing is held on a streaming connection.)
  send_limit limit(*this, o);
  const under_way now(*this);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read from
  auto l = vtr::lease::borrow({const_cast<std::byte*>(data.data()), data.size()});
  l.commit(static_cast<std::uint32_t>(data.size()));
  auto&& f = coroutine_frame_allocator();
  auto c = co_await io::write_all(std::allocator_arg, f, *s_, std::move(l), limit.token(), o);
  co_return c.status.has_value();
}

// A gather table (io::gather) in `g`, whose borrowed ranges stay valid until this
// returns: one write where the stream has write_gather.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::send_gather(vtr::lease g,
                                                                         io::write_mode o) {
  send_limit limit(*this, o);
  const under_way now(*this);
  auto&& f = coroutine_frame_allocator();
  auto c =
      co_await io::write_all_gather(std::allocator_arg, f, *s_, std::move(g), limit.token(), o);
  co_return c.status.has_value();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::next_request_complete(
    std::span<const char> rest) const noexcept {
  if (rest.empty())
    return false;
  // Room for the entries of a typical head on this (plain) function's stack. The arena draws on
  // no memory past the room, so a head with more fields is not looked into, and its response is
  // not held: the lines are counted up to the first empty one, and the parser sees no more.
  constexpr std::size_t most_fields = 16;
  std::size_t end = 0;
  for (std::size_t lines = 0;; ++lines) { // with the request line and the empty one
    const void* const feed = std::memchr(rest.data() + end, '\n', rest.size() - end);
    if (feed == nullptr || lines == most_fields + 2)
      return false;
    const std::size_t from = std::exchange(
        end, static_cast<std::size_t>(static_cast<const char*>(feed) - rest.data()) + 1);
    if (end - from <= 2) // CR LF
      break;
  }
  alignas(alloc::arena::fast_align)
      std::byte scratch[alloc::arena::header_bytes + most_fields * field_entry_bytes];
  alloc::arena entries(scratch);
  head_parser p;
  request_head h;
  if (p.feed(rest.first(end), cfg_->limits, h, entries) != head_state::complete)
    return false;
  if (h.body == framing::none)
    return true;
  // A body already here in full (a client waiting for 100 Continue sent none).
  return h.body == framing::length && !h.expect_continue &&
         rest.size() - p.head_size() >= h.content_length;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::try_hold(vtr::lease& out) noexcept {
  if (held_.empty()) {
    // The last buffer is the next answer's: held, it would cost that request a 503. (A
    // growing pool with none at hand is asked for one, which then lies ready; its "no" is
    // among the pool's acquire_failures, though no request was refused.)
    if (resp_pool_->stats().cached_bytes == 0 && resp_pool_->try_acquire().empty()) [[unlikely]]
      return false;
    held_ = std::move(out);
  } else if (held_.tailroom() >= out.size()) {
    std::memcpy(held_.append(out.size()).data(), out.bytes().data(), out.size());
    out = {};
  } else {
    return false; // no room behind what is held: both go now (send() puts the held first)
  }
  ++stats_->batched;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::send_raw(std::string_view s) {
  vtr::lease l = resp_pool_->try_acquire();
  if (l.empty() || l.tailroom() < s.size())
    co_return false;
  std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
  co_return co_await send(std::move(l));
}

// `fallback`, if given, is used when the response pool is empty: a buffer the closing
// connection no longer needs (its input). A held response goes out first (send() puts it in
// front), and alone when there is no buffer for the error: it answers the requests before this
// one, which must not lose it to the close.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::send_error(std::uint16_t status,
                                                                        const char* why,
                                                                        vtr::lease* fallback) {
  if constexpr (watches_peer) // a kept read has the room of `fallback`
    co_await read_ended{watch_.peer};
  vtr::lease out = error_response(status, why, fallback);
  if (!out.empty() || !held_.empty())
    (void)co_await send(std::move(out), last_write(false)); // the connection closes next
}

// The error response, head and body, ready to send; empty when no buffer was to be had. The
// body is the handler's refusal_response's when it has one and writes any, else `why`.
// Built here, not in send_error, so the `response` stays out of the coroutine frame.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::lease
connection<Stream, Timers, Handler, Frames>::error_response(std::uint16_t status, const char* why,
                                                            vtr::lease* fallback) noexcept {
  vtr::lease out = resp_pool_->try_acquire(response::header_room);
  if (out.empty() && fallback != nullptr && fallback->capacity() > response::header_room) {
    out = std::move(*fallback);
    out.clear(response::header_room);
  }
  if (out.empty())
    return out;
  response rs(out);
  rs.status = status;
  bool has_body = false;
  if constexpr (refusing_handler<Handler>) {
    h_->refusal_response(arena_taken_ ? nullptr : refused_, why, rs);
    if (rs.forwarded_ || !detail::refuses(rs.status)) { // neither is this answer's to send
      rs.forwarded_ = {};
      rs.status = status;
    }
    has_body = out.size() != 0;
  }
  if (!has_body) {
    rs.write(why);
    rs.write("\n");
  }
  const std::uint32_t size = out.size();
  if (to_head_) // RFC 9110 9.3.2: the size that GET would have, and no content
    out.clear(out.headroom());
  if (!write_head(out, rs, body_kind::length, size, false))
    out = {};
  return out;
}

// Graceful close: FIN, then discard input until EOF or the linger time, so unread input
// does not turn the close into a reset. The connection's own buffer is reused for the
// discarding: a lingering connection holding a second one emptied the pool under churn
// (wrk reconnecting every max_requests_per_connection), and new connections were then
// turned away. Without a buffer (it went into an error response), any free one serves.
// Where a reset has to cut an answer, the same wait comes before it when a whole answer went
// before the cut one, which the reset would take along; the connection's first answer is cut at
// once.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::finish(vtr::lease& scratch,
                                                                    io::cancel_token stop) {
  // Nothing is held here: a response is held only when the next request is complete in
  // the buffer and the server is not stopping, and every way that request's handling ends
  // sends it: before a streaming handler runs, while an awaited one waits, and else in front
  // of its own response or of send_error's, which goes alone when there is no buffer for the
  // error. Only a failed send leaves it, and the connection is lost then. (A send from here
  // would add a send frame to the connection's merged frame under Clang, beyond the 16 KiB
  // class the M1 composition provides.)
  held_ = {};
  const auto how = ending_.how(stop.requested());
  const bool cuts = how == detail::connection_ending::close::reset;
  if (how == detail::connection_ending::close::flush_first) {
    auto leaving = send_held(io::flush | io::end);
    (void)co_await std::move(leaving);
  }
  if constexpr (requires { s_->no_more_requests(); })
    if (!cuts)
      s_->no_more_requests();
  // A kept read ends here, whatever ended run()'s loop: a send that failed, or the stop behind an
  // answer. What it brings is discarded with the rest. Behind the flush: a TLS read that waits
  // for room behind the answer ends the output when it is canceled.
  if constexpr (watches_peer)
    co_await read_ended{watch_.peer};
  if constexpr (lends_room)
    room_->leave(); // the reads below take the whole buffer, where no read has a part of it
  if (cuts)
    co_return; // the destructor's
  // A reset that waits says nothing of an end before it: the client would take that for the end of
  // the answer that was cut.
  bool resets = false;
  if constexpr (streaming || mixed)
    resets = how == detail::connection_ending::close::late_reset;
  if (!resets)
    (void)s_->shutdown_write();
  // The client may have sent more than was read, and the server's stop makes no reset out of its
  // answer. A connection that waited for a request ends with the stop.
  const io::cancel_token ends = ending_.ends_with_stop() ? stop : cfg_->cut;
  const time::instant until = t_->now() + cfg_->linger;
  if (scratch.empty())
    scratch = conn_pool_->try_acquire();
  if (scratch.empty())
    scratch = resp_pool_->try_acquire();
  auto r = read_result::data;
  { // the phase ends before the wait below begins, which has its room in the frame then
    read_phase linger = phase(until, ends);
    while (!scratch.empty() && t_->now() < until && !ends.requested()) {
      scratch.clear();
      r = co_await read_in(scratch, linger, ends);
      if (r != read_result::data)
        break;
    }
  }
  if constexpr (streaming || mixed) {
    if (resets && r == read_result::eof) // it has sent all, and may still read
      co_await io::pause_until(*t_, until, ends);
  }
  if (!resets) // else the destructor's
    s_->close();
}

} // namespace vtr::http
