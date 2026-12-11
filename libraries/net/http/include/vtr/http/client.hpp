// HTTP/1.1 client over any io::byte_stream and io::timer_service: one request at a time on
// a connection (no pipelining), kept alive when the server allows it.
//
//   http::client c(stream, timers, pool, cfg, stats);
//   c.begin("GET", "/", "example.com");    // the head is buffered: no I/O yet
//   c.add_field("Accept", "*/*");
//   co_await c.finish();                    // no body: the head goes out alone
//   auto head = co_await c.receive();       // the response head (1xx skipped)
//   for (;;) { auto piece = co_await c.read(); ... empty at the end }
//
// Request bodies are written like a streamed server response: write(span) copies into the
// request buffer, write(lease) sends an owned buffer without a copy (the head goes in its
// headroom when it fits, so head and content leave in one send), write_borrowed(span)
// sends from the caller's memory, flush() sends what is buffered with write_option::flush.
// The body has a Content-Length when declared (set_content_length) or when finish() comes
// before anything was sent; otherwise it is chunked. A prepared request (decision 0028)
// gives the request line and a prepared field set validated once; add_field adds per
// request fields after it.
//
// Responses are parsed strictly (response_parser); bodies are read in pieces borrowed from
// the connection buffer until the next read (length, chunked with trailers, or until
// close). Every read and send has a deadline. A failure of any kind leaves the client
// broken: close the stream.
#pragma once

#include <concepts>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/detail/scan.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

// A request line with a prepared field set (prepare_request_fields or prepare_into with
// prepared_for::request). Its strings are borrowed for as long as requests use it.
struct prepared_request {
  std::string_view method, target;
  prepared_view fields;
};

struct client_config {
  // Response head size and field count; max_body bounds a declared Content-Length and
  // the decoded chunked total (unbounded by default: bodies are streamed).
  limits lim = [] {
    limits l;
    l.max_body = std::numeric_limits<std::uint64_t>::max();
    return l;
  }();
  time::duration write_timeout = time::seconds(30);
  time::duration read_timeout = time::seconds(30); // each read
  // The whole response head (interim responses included) and the whole body, each from
  // when it starts: a server sending a byte now and then stays within read_timeout but
  // not within these. The body's is unbounded by default (bodies are streamed; set it
  // when the use has a bound, as a proxy does).
  time::duration head_timeout = time::seconds(30);
  time::duration body_timeout = time::duration::max();
  // The request head's largest size (request line, Host, the prepared set, the fields
  // and the framing field): a request that would exceed it is refused by begin() or
  // add_field(), not sent.
  std::uint32_t max_request_head = 1024;
};

struct client_stats {
  std::uint64_t requests = 0, responses = 0, interim = 0, bad_responses = 0, timeouts = 0,
                timer_failures = 0;
};

// `Frames`: where the member coroutines' frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the client.
template <io::byte_stream Stream, io::timer_service Timers, class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);
  enum class body_kind : std::uint8_t { none, length, chunked };
  enum class phase : std::uint8_t { idle, request, response, body, done, broken };

public:
  static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
  static constexpr unsigned max_fields = 8;

  // `pool` supplies the request buffer and the response buffer (one of each while a
  // request is in flight); the response head and a body piece must fit the latter.
  client(Stream& s, Timers& t, buffer_pool& pool, const client_config& cfg, client_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : s_(&s), t_(&t), pool_(&pool), cfg_(&cfg), stats_(&stats), frames_(frames) {}
  client(const client&) = delete;

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // Starts a request (the previous response must have been read to its end). Nothing is
  // sent yet. False, with nothing started, for an invalid method, target or host, a busy
  // or broken client, or no buffer.
  bool begin(std::string_view method, std::string_view target, std::string_view host) noexcept {
    return start(method, target, host, {});
  }
  // `host` may be empty when the prepared set holds Host.
  bool begin(const prepared_request& p, std::string_view host = {}) noexcept {
    if (p.fields.use != prepared_for::request || (host.empty() && !p.fields.has(has_host)))
      return false;
    return start(p.method, p.target, host, p.fields);
  }
  // A per-request field (validated); name and value are borrowed until the head is sent.
  // False (nothing added) when the head would no longer fit max_request_head.
  bool add_field(std::string_view name, std::string_view value) noexcept {
    if (phase_ != phase::request || head_sent_ || field_count_ == max_fields ||
        !detail::prepared_name_ok(name) || !detail::prepared_value_ok(value) ||
        detail::owned_by_connection(name, prepared_for::request, 0) || iequal(name, "Host"))
      return false;
    fields_[field_count_++] = {name, value};
    if (!head_fits()) {
      --field_count_;
      return false;
    }
    return true;
  }
  // Declares the body's length (before anything is sent): the body is then not chunked.
  bool set_content_length(std::uint64_t n) noexcept {
    if (phase_ != phase::request || head_sent_)
      return false;
    content_length_ = n;
    return true;
  }

  vtr::task<bool> write(std::string_view s) {
    co_return co_await write(std::as_bytes(std::span(s.data(), s.size())));
  }
  vtr::task<bool> write(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    co_return co_await copy_in(data);
  }
  // An owned buffer, sent without a copy when it has room for chunk framing; the first
  // carries the head in its headroom when that fits.
  vtr::task<bool> write(vtr::lease l) {
    if (!admit(l.size()))
      co_return false;
    co_return co_await write_lease(std::move(l));
  }
  // Bytes from the caller's memory, valid until this returns (what fits a request buffer
  // is copied; more is sent from where it is, chunk framing around it).
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    co_return co_await send_from(data);
  }

private:
  // Every write passes here first: bytes beyond a declared Content-Length are refused
  // before any is sent, and the client is broken (close the stream), since sending them
  // would put them where the server reads the next request (request smuggling).
  bool admit(std::size_t n) noexcept {
    if (phase_ != phase::request)
      return false;
    if (content_length_ != unknown_length &&
        (accepted_ > content_length_ || n > content_length_ - accepted_))
      return fail();
    accepted_ += n;
    return true;
  }
  vtr::task<bool> copy_in(std::span<const std::byte> data) {
    while (!data.empty()) {
      if (phase_ != phase::request)
        co_return false;
      if (!ensure_buffer())
        co_return fail();
      const std::size_t room = pending_.tailroom() - chunk_tail;
      const std::size_t n = std::min(room, data.size());
      std::memcpy(pending_.append(static_cast<std::uint32_t>(n)).data(), data.data(), n);
      data = data.subspan(n);
      if (pending_.tailroom() == chunk_tail && !co_await send_pending(io::write_option::none))
        co_return false;
    }
    co_return phase_ == phase::request;
  }
  vtr::task<bool> write_lease(vtr::lease l) {
    if (phase_ != phase::request)
      co_return false;
    if (l.size() == 0)
      co_return true;
    if (!head_sent_ && pending_.empty()) {
      choose_framing(false);
      const bool chunked = kind_ == body_kind::chunked;
      const std::size_t need = head_size() + (chunked ? chunk_head : 0);
      if (l.headroom() >= need && (!chunked || l.tailroom() >= chunk_tail)) {
        written_ += l.size();
        if (chunked)
          frame_chunk(l);
        put_head(l);
        if (!co_await send(std::move(l), io::write_option::none))
          co_return fail();
        co_return true;
      }
    }
    if (!co_await send_pending(io::write_option::none))
      co_return false;
    if (l.headroom() < chunk_head || l.tailroom() < chunk_tail)
      co_return co_await copy_in(std::span<const std::byte>(l.bytes()));
    written_ += l.size();
    if (kind_ == body_kind::chunked)
      frame_chunk(l);
    if (!co_await send(std::move(l), io::write_option::none))
      co_return fail();
    co_return true;
  }
  vtr::task<bool> send_from(std::span<const std::byte> data) {
    if (phase_ != phase::request)
      co_return false;
    if (data.empty())
      co_return true;
    if (!ensure_buffer())
      co_return fail();
    if (data.size() <= pending_.tailroom() - chunk_tail)
      co_return co_await copy_in(data);
    if (!co_await send_pending(io::write_option::none))
      co_return false;
    written_ += data.size();
    if (kind_ == body_kind::chunked) {
      vtr::lease h = pool_->try_acquire(chunk_head);
      if (h.empty())
        co_return fail();
      frame_chunk_head(h, data.size());
      if (!co_await send(std::move(h), io::write_option::none))
        co_return fail();
    }
    if (!co_await send_borrowed(data))
      co_return fail();
    if (kind_ == body_kind::chunked) {
      static constexpr char crlf[2] = {'\r', '\n'};
      if (!co_await send_borrowed(std::as_bytes(std::span(crlf))))
        co_return fail();
    }
    co_return true;
  }

public:
  // Sends the head (complete with the fields so far) and what is buffered, with
  // write_option::flush.
  vtr::task<bool> flush() { return send_pending(io::write_option::flush); }
  // Ends the request: the rest of the body (the last chunk when chunked) goes out, with
  // the head when nothing was sent before. A declared length not met fails before the
  // last send (the server would wait for the rest).
  vtr::task<bool> finish() {
    if (phase_ != phase::request)
      co_return false;
    if (kind_ == body_kind::length || content_length_ != unknown_length) {
      if (accepted_ != content_length_)
        co_return fail(); // the declared length was not met
    }
    if (!head_sent_)
      choose_framing(true);
    if (!ensure_buffer())
      co_return fail();
    vtr::lease l = std::move(pending_);
    written_ += l.size();
    if (kind_ == body_kind::chunked) {
      if (l.size())
        frame_chunk(l);
      if (l.tailroom() < 5) {
        // No room for the last chunk behind the data: the data goes first.
        if (!head_sent_)
          put_head(l);
        if (!co_await send(std::move(l), io::write_option::none))
          co_return fail();
        l = pool_->try_acquire(0);
        if (l.empty() || l.tailroom() < 5)
          co_return fail();
      }
      std::memcpy(l.append(5).data(), "0\r\n\r\n", 5);
    }
    if (!head_sent_)
      put_head(l);
    if (l.size() && !co_await send(std::move(l), io::write_option::flush))
      co_return fail();
    phase_ = phase::response;
    response_started_ = t_->now();
    co_return true;
  }

  // The response head, interim (1xx) responses skipped (but 101, which ends HTTP here).
  // Valid until the next begin().
  vtr::task<io::result<const response_head*>> receive() {
    if (phase_ != phase::response)
      co_return std::unexpected(io::error::invalid_argument);
    in_ = pool_->try_acquire();
    if (in_.empty()) {
      fail();
      co_return std::unexpected(io::error::no_buffer_space);
    }
    for (;;) {
      parser_.reset();
      for (;;) {
        const auto st =
            // The buffer is ours: obs-folds are unfolded in place (RFC 9112 5.2).
            parser_.feed_unfolding({reinterpret_cast<char*>(in_.bytes().data()), in_.size()},
                                   cfg_->lim, head_request_, head_);
        if (st == head_state::complete)
          break;
        if (st == head_state::failed) {
          ++stats_->bad_responses;
          fail();
          co_return std::unexpected(io::error::io_failure);
        }
        auto more = co_await read_more();
        if (!more || *more == 0) { // an error, or the stream ended inside the head
          if (more)
            ++stats_->bad_responses;
          fail();
          co_return std::unexpected(more ? io::error::connection_reset : more.error());
        }
      }
      const std::size_t hs = parser_.head_size();
      if (head_.interim() && head_.status != 101) {
        ++stats_->interim;
        drop_front(hs); // nothing refers to an interim head
        continue;
      }
      body_from_ = hs;
      break;
    }
    ++stats_->responses;
    if (head_.status == 101)
      head_.keep_alive = false; // the connection is no longer HTTP/1.1
    remaining_ = head_.content_length;
    dec_ = {};
    returned_ = 0;
    phase_ = head_.body == response_framing::none ? phase::done : phase::body;
    body_started_ = t_->now();
    co_return &head_;
  }

  // The next piece of the body, borrowed from the connection buffer until the next call;
  // empty at the end (then the head's trailers() are filled for a chunked body).
  vtr::task<io::result<std::span<const std::byte>>> read() {
    if (phase_ == phase::done)
      co_return std::span<const std::byte>{};
    if (phase_ != phase::body)
      co_return std::unexpected(io::error::invalid_argument);
    drop_returned();
    for (;;) {
      const std::size_t avail = in_.size() - body_from_;
      switch (head_.body) {
      case response_framing::length:
        if (avail > 0) {
          const std::size_t n =
              static_cast<std::size_t>(std::min<std::uint64_t>(avail, remaining_));
          remaining_ -= n;
          returned_ = n;
          if (remaining_ == 0)
            end_body(n);
          co_return body_bytes(n);
        }
        break;
      case response_framing::until_close:
        if (avail > 0) {
          returned_ = avail;
          co_return body_bytes(avail);
        }
        break;
      case response_framing::chunked:
        if (avail > 0) {
          auto buf = std::span(reinterpret_cast<char*>(in_.bytes().data()) + body_from_, avail);
          const auto r = dec_.feed(buf, cfg_->lim);
          if (r.failed) {
            ++stats_->bad_responses;
            fail();
            co_return std::unexpected(io::error::io_failure);
          }
          // Trailer bytes come in pieces over several calls: kept in a buffer of their own.
          if (r.trailer_size) {
            if (trailers_.empty())
              trailers_ = pool_->try_acquire();
            if (trailers_.empty() || trailers_.tailroom() < r.trailer_size) {
              ++stats_->bad_responses;
              fail();
              co_return std::unexpected(io::error::message_too_long);
            }
            std::memcpy(trailers_.append(static_cast<std::uint32_t>(r.trailer_size)).data(),
                        buf.data() + r.trailer_from, r.trailer_size);
          }
          if (r.done) {
            parse_error err;
            // The trailer buffer is ours too: obs-folds are unfolded in place (RFC 9112 5.2).
            const std::span<char> tr(reinterpret_cast<char*>(trailers_.bytes().data()),
                                     trailers_.empty() ? 0 : trailers_.size());
            if (!parse_response_trailers_unfolding(tr, cfg_->lim, head_, err)) {
              ++stats_->bad_responses;
              fail();
              co_return std::unexpected(io::error::io_failure);
            }
            // Extra bytes after the message: the server sent something unasked.
            if (r.consumed != avail)
              head_.keep_alive = false;
            phase_ = phase::done;
            co_return body_bytes(r.produced);
          }
          chunk_consumed_ = r.consumed;
          returned_ = r.produced;
          if (r.produced > 0)
            co_return body_bytes(r.produced);
          drop_returned(); // all of it was framing
        }
        break;
      case response_framing::none:
        phase_ = phase::done;
        co_return std::span<const std::byte>{};
      }
      auto more = co_await read_more();
      if (!more) {
        fail();
        co_return std::unexpected(more.error());
      }
      if (*more == 0) { // end of stream
        if (head_.body == response_framing::until_close) {
          phase_ = phase::done;
          co_return std::span<const std::byte>{};
        }
        ++stats_->bad_responses;
        fail();
        co_return std::unexpected(io::error::connection_reset); // the body was cut short
      }
    }
  }

  // The connection can carry another request: the last response was read to its end and
  // allowed it.
  [[nodiscard]] bool reusable() const noexcept {
    return (phase_ == phase::done && head_.keep_alive) || phase_ == phase::idle;
  }
  [[nodiscard]] bool broken() const noexcept { return phase_ == phase::broken; }
  [[nodiscard]] const parse_error& error() const noexcept { return parser_.error(); }

private:
  static constexpr std::uint32_t chunk_head = 18; // 16 hex digits and CR LF
  static constexpr std::uint32_t chunk_tail = 2;

  bool start(std::string_view method, std::string_view target, std::string_view host,
             prepared_view prepared) noexcept {
    if (!reusable())
      return false;
    if (!detail::prepared_name_ok(method) || target.empty() ||
        detail::invalid_target_char(target) != target.size() || !detail::prepared_value_ok(host) ||
        host.find(' ') != std::string_view::npos)
      return false;
    in_ = {};
    pending_ = {};
    trailers_ = {};
    method_ = method;
    target_ = target;
    host_ = host;
    prepared_ = prepared;
    field_count_ = 0;
    content_length_ = unknown_length;
    written_ = accepted_ = 0;
    head_sent_ = false;
    kind_ = body_kind::none;
    head_request_ = method == "HEAD";
    head_.clear();
    if (!head_fits())
      return false; // nothing started: the client stays as it was
    phase_ = phase::request;
    ++stats_->requests;
    return true;
  }
  // The head as it stands, with the larger framing field it could get (a 20-digit
  // Content-Length), within max_request_head.
  [[nodiscard]] bool head_fits() const noexcept {
    std::size_t n = 0;
    format_head([&](std::string_view s) { n += s.size(); });
    return n + 38 <= cfg_->max_request_head; // "Content-Length: " 20 digits CR LF
  }
  // The deadline of the next read: read_timeout, within the head's or the body's.
  [[nodiscard]] time::instant read_deadline() const noexcept {
    const time::instant each = t_->now() + cfg_->read_timeout;
    const time::instant whole = phase_ == phase::body ? body_started_ + cfg_->body_timeout
                                                      : response_started_ + cfg_->head_timeout;
    return whole < each ? whole : each;
  }
  bool fail() noexcept {
    phase_ = phase::broken;
    pending_ = {};
    return false;
  }
  bool ensure_buffer() noexcept {
    if (!pending_.empty())
      return true;
    pending_ = pool_->try_acquire(head_sent_ ? chunk_head : cfg_->max_request_head + chunk_head);
    return !pending_.empty() && pending_.tailroom() > chunk_tail;
  }
  // `ending`: finish() before anything was sent, so the buffered size is the length.
  void choose_framing(bool ending) noexcept {
    if (content_length_ != unknown_length) {
      kind_ = body_kind::length;
    } else if (ending) {
      const std::uint64_t buffered = pending_.empty() ? 0 : pending_.size();
      kind_ = buffered ? body_kind::length : body_kind::none;
      content_length_ = buffered;
    } else {
      kind_ = body_kind::chunked;
    }
    // The head is fixed from here: counted once, written once (put_head).
    std::size_t n = 0;
    format_head([&](std::string_view s) { n += s.size(); });
    head_bytes_ = static_cast<std::uint32_t>(n);
  }
  template <class Put>
  void format_head(Put&& put) const noexcept {
    put(method_);
    put(" ");
    put(target_);
    put(" HTTP/1.1\r\n");
    if (!prepared_.has(has_host)) {
      put("Host: ");
      put(host_);
      put("\r\n");
    }
    put(prepared_.image);
    for (unsigned i = 0; i < field_count_; ++i) {
      put(fields_[i].name);
      put(": ");
      put(fields_[i].value);
      put("\r\n");
    }
    if (kind_ == body_kind::length) {
      char d[20];
      int k = 20;
      std::uint64_t v = content_length_;
      do
        d[--k] = static_cast<char>('0' + v % 10);
      while (v /= 10);
      put("Content-Length: ");
      put(std::string_view(d + k, static_cast<std::size_t>(20 - k)));
      put("\r\n");
    } else if (kind_ == body_kind::chunked) {
      put("Transfer-Encoding: chunked\r\n");
    }
    put("\r\n");
  }
  // Valid once choose_framing() ran.
  [[nodiscard]] std::size_t head_size() const noexcept { return head_bytes_; }
  // Puts the head in front of `l` (which has the room: head_fits() held when the head
  // was built, and the request buffer has max_request_head of headroom).
  void put_head(vtr::lease& l) noexcept {
    const std::size_t n = head_size();
    auto p = l.prepend(static_cast<std::uint32_t>(n));
    std::size_t at = 0;
    format_head([&](std::string_view s) {
      if (!s.empty())
        std::memcpy(p.data() + at, s.data(), s.size());
      at += s.size();
    });
    head_sent_ = true;
  }
  vtr::task<bool> send_pending(io::write_option o) {
    if (phase_ != phase::request)
      co_return false;
    if (!head_sent_) {
      if (!ensure_buffer())
        co_return fail();
      choose_framing(false);
      if (head_size() > pending_.headroom())
        co_return fail(); // the head does not fit its room
    }
    if (pending_.empty())
      co_return true;
    vtr::lease l = std::move(pending_);
    written_ += l.size();
    if (kind_ == body_kind::chunked && l.size())
      frame_chunk(l);
    if (!head_sent_)
      put_head(l);
    if (l.size() == 0)
      co_return true;
    if (!co_await send(std::move(l), o))
      co_return fail();
    co_return true;
  }
  static void frame_chunk_head(vtr::lease& l, std::size_t size) noexcept {
    char hex[16];
    int n = 0;
    for (std::uint64_t v = size; v || n == 0; v >>= 4)
      hex[n++] = "0123456789abcdef"[v & 15];
    auto p = l.append(static_cast<std::uint32_t>(n + 2));
    for (int i = 0; i < n; ++i)
      p[static_cast<std::size_t>(i)] = std::byte(hex[n - 1 - i]);
    p[static_cast<std::size_t>(n)] = std::byte{'\r'};
    p[static_cast<std::size_t>(n) + 1] = std::byte{'\n'};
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

  vtr::task<bool> send(vtr::lease l, io::write_option o) {
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
    if (!dl.active()) {
      ++stats_->timer_failures;
      co_return false;
    }
    auto&& f = coroutine_frame_allocator();
    auto c = co_await io::send_owned(std::allocator_arg, f, *s_, std::move(l), src.token(), o);
    if (!c.status && c.status.error() == io::error::canceled)
      ++stats_->timeouts;
    co_return c.status.has_value();
  }
  vtr::task<bool> send_borrowed(std::span<const std::byte> data) {
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
    if (!dl.active()) {
      ++stats_->timer_failures;
      co_return false;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read from
    auto l = vtr::lease::borrow({const_cast<std::byte*>(data.data()), data.size()});
    l.commit(static_cast<std::uint32_t>(data.size()));
    auto&& f = coroutine_frame_allocator();
    auto c = co_await io::write_all(std::allocator_arg, f, *s_, std::move(l), src.token());
    co_return c.status.has_value();
  }
  // Reads more into the response buffer: the byte count, 0 at the end of the stream.
  vtr::task<io::result<std::size_t>> read_more() {
    if (in_.tailroom() == 0) { // a head or a chunk line larger than the buffer
      ++stats_->bad_responses;
      co_return std::unexpected(io::error::message_too_long);
    }
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, read_deadline());
    if (!dl.active()) {
      ++stats_->timer_failures;
      co_return std::unexpected(io::error::no_buffer_space);
    }
    auto c = co_await s_->read(std::move(in_), src.token());
    in_ = std::move(c.buffer);
    if (!c.status) {
      if (c.status.error() == io::error::canceled)
        ++stats_->timeouts;
      co_return std::unexpected(c.status.error());
    }
    co_return *c.status;
  }
  std::span<const std::byte> body_bytes(std::size_t n) const noexcept {
    return in_.bytes().subspan(body_from_, n);
  }
  void drop_front(std::size_t n) noexcept {
    const std::size_t rest = in_.size() - n;
    if (rest)
      std::memmove(in_.bytes().data(), in_.bytes().data() + n, rest);
    in_.trim_back(static_cast<std::uint32_t>(n));
  }
  // Drops the body bytes handed out by the last read (and, chunked, the framing consumed
  // with them), keeping the head before them.
  void drop_returned() noexcept {
    const std::size_t n = head_.body == response_framing::chunked ? chunk_consumed_ : returned_;
    if (n == 0)
      return;
    const std::size_t rest = in_.size() - body_from_ - n;
    std::byte* base = in_.bytes().data() + body_from_;
    if (rest)
      std::memmove(base, base + n, rest);
    in_.trim_back(static_cast<std::uint32_t>(n));
    returned_ = chunk_consumed_ = 0;
  }
  void end_body(std::size_t last) noexcept {
    // Bytes past the declared length: the server sent something unasked.
    if (in_.size() - body_from_ > last)
      head_.keep_alive = false;
    phase_ = phase::done;
  }

  Stream* s_;
  Timers* t_;
  buffer_pool* pool_;
  const client_config* cfg_;
  client_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  phase phase_ = phase::idle;
  // the request
  std::string_view method_, target_, host_;
  prepared_view prepared_{};
  field fields_[max_fields]{};
  unsigned field_count_ = 0;
  std::uint64_t content_length_ = unknown_length;
  std::uint64_t written_ = 0;
  std::uint64_t accepted_ = 0; // body bytes the caller has written (admit)
  time::instant response_started_{}, body_started_{};
  body_kind kind_ = body_kind::none;
  std::uint32_t head_bytes_ = 0; // the head's size, counted once when the framing is chosen
  bool head_sent_ = false;
  bool head_request_ = false;
  vtr::lease pending_;
  // the response
  vtr::lease in_;
  vtr::lease trailers_; // a chunked body's trailer section, once it starts
  response_parser parser_;
  response_head head_;
  chunked_decoder dec_;
  std::size_t body_from_ = 0;
  std::uint64_t remaining_ = 0;
  std::size_t returned_ = 0, chunk_consumed_ = 0;
};

} // namespace vtr::http
