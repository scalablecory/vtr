// HTTP/1.1 server connection handling, generic over any io::byte_stream (the transport
// adapter concept: simulated streams, io_uring TCP, native TCP) and any io::timer_service.
// It depends on no executor, transport or platform.
//
// One connection: read the head into the connection buffer (absolute deadline, so a slow
// sender cannot extend it), validate it, read the body (Content-Length or chunked, also
// under a deadline) into the same buffer, call the handler, write the response, and keep
// the connection for the next request (pipelined bytes stay buffered) unless either side
// asked to close. Errors answer with the parser's status and close. Closing is graceful:
// shut down writing, drain input briefly, then close, so the response is not lost to a
// reset.
#pragma once

#include <cstring>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

struct server_config {
  http::limits limits{};
  time::duration idle_timeout = time::seconds(30);  // waiting for a request's first byte
  time::duration head_timeout = time::seconds(10);  // first byte to end of head
  time::duration body_timeout = time::seconds(30);  // end of head to end of body
  time::duration write_timeout = time::seconds(30); // one response
  time::duration linger = time::seconds(1);         // draining input before close
  std::uint32_t max_requests_per_connection = 1000;
  std::string_view server_name = "vtr";
};

// The request as the handler sees it: the head and the complete body, both borrowed from
// the connection buffer for the duration of the handler call. Copy what must outlive it.
struct request {
  const request_head& head;
  std::span<const std::byte> body;
  [[nodiscard]] std::string_view method() const noexcept { return head.method; }
  [[nodiscard]] std::string_view target() const noexcept { return head.target; }
  // Path without query.
  [[nodiscard]] std::string_view path() const noexcept {
    return head.target.substr(0, head.target.find('?'));
  }
};

// The response: status, a few extra fields, and a body written into the response buffer.
class response {
public:
  static constexpr std::uint32_t header_room = 512;
  static constexpr unsigned max_extra = 8;

  explicit response(vtr::lease& buf) noexcept : buf_(&buf) {}
  std::uint16_t status = 200;
  std::string_view content_type = "text/plain; charset=utf-8";
  bool close = false; // ask to close the connection after this response

  // Adds a field; name and value must stay valid until the handler returns and must not
  // contain CR, LF or NUL (fields failing that are dropped).
  bool add_field(std::string_view name, std::string_view value) noexcept {
    if (extra_count_ == max_extra)
      return false;
    for (char c : name)
      if (!is_tchar(c))
        return false;
    for (char c : value)
      if (c == '\r' || c == '\n' || c == '\0')
        return false;
    extra_[extra_count_++] = {name, value};
    return true;
  }
  // Appends body bytes; false (and nothing appended) when the buffer is full.
  bool write(std::string_view s) noexcept {
    if (s.size() > buf_->tailroom())
      return false;
    std::memcpy(buf_->append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
    return true;
  }
  // Appends an unsigned decimal.
  bool write_number(std::uint64_t v) noexcept {
    char d[20];
    int n = 0;
    do
      d[n++] = static_cast<char>('0' + v % 10);
    while (v /= 10);
    char out[20];
    for (int i = 0; i < n; ++i)
      out[i] = d[n - 1 - i];
    return write({out, static_cast<std::size_t>(n)});
  }
  [[nodiscard]] std::size_t body_size() const noexcept { return buf_->size(); }

private:
  template <io::byte_stream, io::timer_service, class>
  friend class connection;
  vtr::lease* buf_;
  field extra_[max_extra]{};
  unsigned extra_count_ = 0;
};

template <class H>
concept handler = requires(H& h, const request& rq, response& rs) { h(rq, rs); };

struct server_stats {
  std::uint64_t connections = 0, requests = 0, bad_requests = 0, timeouts = 0,
                rejected_connections = 0, pipelined = 0;
  std::uint64_t active = 0; // connections being served now
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
class connection {
public:
  // `conn_pool` buffers hold one request head plus body (their capacity bounds both);
  // `resp_pool` buffers hold one response.
  connection(Stream& s, Timers& t, buffer_pool& conn_pool, buffer_pool& resp_pool, Handler& h,
             const server_config& cfg, server_stats& stats) noexcept
      : s_(&s), t_(&t), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&h), cfg_(&cfg),
        stats_(&stats) {}

  vtr::task<void> run(io::cancel_token stop) {
    ++stats_->connections;
    vtr::lease in = conn_pool_->try_acquire();
    if (in.empty()) {
      s_->close();
      co_return;
    }
    for (std::uint32_t served = 0; served < cfg_->max_requests_per_connection && !stop.requested();
         ++served) {
      const bool keep = co_await one_request(in, stop);
      if (!keep)
        break;
    }
    co_await finish(stop);
  }

private:
  enum class read_result : std::uint8_t { data, eof, timeout, failed };

  // Reads more input into `in` (appending) until `deadline`.
  vtr::task<read_result> read_more(vtr::lease& in, time::instant deadline, io::cancel_token stop) {
    if (in.tailroom() == 0)
      co_return read_result::failed;
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(*t_, src.source(), deadline);
    auto c = co_await s_->read(std::move(in), src.token());
    in = std::move(c.buffer);
    if (!c.status) {
      if (c.status.error() == io::error::canceled && !stop.requested())
        co_return read_result::timeout;
      co_return read_result::failed;
    }
    co_return *c.status == 0 ? read_result::eof : read_result::data;
  }

  static std::span<const char> chars(const vtr::lease& l) noexcept {
    return {reinterpret_cast<const char*>(l.bytes().data()), l.size()};
  }

  // Serves one request from `in` (which may already hold pipelined bytes). Returns whether
  // the connection stays open.
  vtr::task<bool> one_request(vtr::lease& in, io::cancel_token stop) {
    head_parser parser;
    request_head head;
    const limits& lim = cfg_->limits;
    // Wait for the first byte under the idle timeout, the rest of the head under the head
    // timeout.
    if (in.size() == 0) {
      in.clear();
      const auto r = co_await read_more(in, t_->now() + cfg_->idle_timeout, stop);
      if (r != read_result::data)
        co_return false;
    } else {
      ++stats_->pipelined;
    }
    const time::instant head_deadline = t_->now() + cfg_->head_timeout;
    head_state hs;
    while ((hs = parser.feed(chars(in), lim, head)) == head_state::incomplete) {
      if (in.tailroom() == 0) {
        co_await send_error(431, "request head too large");
        co_return false;
      }
      const auto r = co_await read_more(in, head_deadline, stop);
      if (r == read_result::timeout) {
        ++stats_->timeouts;
        co_await send_error(408, "request head timeout");
        co_return false;
      }
      if (r != read_result::data)
        co_return false;
    }
    if (hs == head_state::failed) {
      ++stats_->bad_requests;
      co_await send_error(parser.error().status, parser.error().reason);
      co_return false;
    }
    // Body. The head and decoded body stay contiguous in `in`.
    const std::size_t head_size = parser.head_size();
    const time::instant body_deadline = t_->now() + cfg_->body_timeout;
    std::size_t body_size = 0, consumed = head_size; // consumed: bytes of `in` used by this request
    if (head.body != framing::none && head.expect_continue && in.size() == head_size) {
      if (!co_await send_raw("HTTP/1.1 100 Continue\r\n\r\n"))
        co_return false;
    }
    if (head.body == framing::length) {
      if (head_size + head.content_length > in.capacity() - in.offset()) {
        ++stats_->bad_requests;
        co_await send_error(413, "content too large");
        co_return false;
      }
      while (in.size() < head_size + head.content_length) {
        const auto r = co_await read_more(in, body_deadline, stop);
        if (r == read_result::timeout) {
          ++stats_->timeouts;
          co_await send_error(408, "request body timeout");
          co_return false;
        }
        if (r != read_result::data)
          co_return false;
      }
      body_size = static_cast<std::size_t>(head.content_length);
      consumed = head_size + body_size;
    } else if (head.body == framing::chunked) {
      chunked_decoder dec;
      std::size_t raw = head_size; // next undecoded byte
      for (;;) {
        auto* base = reinterpret_cast<char*>(in.bytes().data());
        auto res = dec.feed({base + raw, in.size() - raw}, lim);
        // Move decoded bytes down to directly follow the previous decoded data.
        std::memmove(base + head_size + body_size, base + raw, res.produced);
        body_size += res.produced;
        raw += res.consumed;
        if (res.failed) {
          ++stats_->bad_requests;
          co_await send_error(dec.error().status, dec.error().reason);
          co_return false;
        }
        // Compact: drop the consumed raw bytes between the decoded body and the rest.
        const std::size_t keep_from = head_size + body_size;
        const std::size_t rest = in.size() - raw;
        std::memmove(base + keep_from, base + raw, rest);
        in.trim_back(static_cast<std::uint32_t>(raw - keep_from));
        raw = keep_from;
        if (res.done)
          break;
        if (in.tailroom() == 0) {
          ++stats_->bad_requests;
          co_await send_error(413, "content too large");
          co_return false;
        }
        const auto r = co_await read_more(in, body_deadline, stop);
        if (r == read_result::timeout) {
          ++stats_->timeouts;
          co_await send_error(408, "request body timeout");
          co_return false;
        }
        if (r != read_result::data)
          co_return false;
      }
      consumed = raw;
    }
    ++stats_->requests;

    // Handler and response.
    vtr::lease out = resp_pool_->try_acquire(response::header_room);
    if (out.empty()) {
      co_await send_error(503, "no response buffer");
      co_return false;
    }
    response rs(out);
    const request rq{head, in.bytes().subspan(head_size, body_size)};
    (*h_)(rq, rs);
    const bool keep = head.keep_alive && !rs.close;
    const bool is_head = head.method == "HEAD";
    if (!write_head(out, rs, keep, is_head))
      co_return false;
    if (!co_await send(std::move(out)))
      co_return false;

    // Keep pipelined bytes, drop this request's.
    const std::size_t rest = in.size() - consumed;
    if (rest)
      std::memmove(in.bytes().data(), in.bytes().data() + consumed, rest);
    in.trim_back(static_cast<std::uint32_t>(consumed));
    co_return keep;
  }

  // Prepends the status line and fields to the body in `out`.
  bool write_head(vtr::lease& out, const response& rs, bool keep, bool is_head) const noexcept {
    char h[response::header_room];
    std::size_t n = 0;
    auto put = [&](std::string_view s) {
      if (n + s.size() <= sizeof h) {
        std::memcpy(h + n, s.data(), s.size());
        n += s.size();
      } else {
        n = sizeof h + 1;
      }
    };
    auto put_num = [&](std::uint64_t v) {
      char d[20];
      int k = 0;
      do
        d[k++] = static_cast<char>('0' + v % 10);
      while (v /= 10);
      while (k)
        put({&d[--k], 1});
    };
    put("HTTP/1.1 ");
    put_num(rs.status);
    put(" ");
    put(reason_phrase(rs.status));
    put("\r\nServer: ");
    put(cfg_->server_name);
    put("\r\nContent-Type: ");
    put(rs.content_type);
    put("\r\nContent-Length: ");
    put_num(out.size());
    put("\r\n");
    for (unsigned i = 0; i < rs.extra_count_; ++i) {
      put(rs.extra_[i].name);
      put(": ");
      put(rs.extra_[i].value);
      put("\r\n");
    }
    if (!keep)
      put("Connection: close\r\n");
    put("\r\n");
    if (n > sizeof h || n > out.headroom())
      return false;
    if (is_head)
      out.clear(out.headroom()); // fields describe the body that GET would send
    std::memcpy(out.prepend(static_cast<std::uint32_t>(n)).data(), h, n);
    return true;
  }

  vtr::task<bool> send(vtr::lease l) {
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
    auto c = co_await io::write_all(*s_, std::move(l), src.token());
    co_return c.status.has_value();
  }

  vtr::task<bool> send_raw(std::string_view s) {
    vtr::lease l = resp_pool_->try_acquire();
    if (l.empty() || l.tailroom() < s.size())
      co_return false;
    std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
    co_return co_await send(std::move(l));
  }

  vtr::task<void> send_error(std::uint16_t status, const char* why) {
    vtr::lease out = resp_pool_->try_acquire(response::header_room);
    if (out.empty())
      co_return;
    response rs(out);
    rs.status = status;
    rs.write(why);
    rs.write("\n");
    if (write_head(out, rs, false, false))
      (void)co_await send(std::move(out));
  }

  // Graceful close: FIN, then discard input until EOF or the linger time.
  vtr::task<void> finish(io::cancel_token stop) {
    (void)s_->shutdown_write();
    const time::instant until = t_->now() + cfg_->linger;
    vtr::lease scratch = conn_pool_->try_acquire();
    while (!scratch.empty() && t_->now() < until && !stop.requested()) {
      scratch.clear();
      const auto r = co_await read_more(scratch, until, stop);
      if (r != read_result::data)
        break;
    }
    s_->close();
  }

  Stream* s_;
  Timers* t_;
  buffer_pool* conn_pool_;
  buffer_pool* resp_pool_;
  Handler* h_;
  const server_config* cfg_;
  server_stats* stats_;
};

// Serves one accepted stream to completion.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  connection<Stream, Timers, Handler> c(s, t, conn_pool, resp_pool, h, cfg, stats);
  co_await c.run(stop);
}

// Accept loop. `Spawner` starts a task without awaiting it (exec::task_scope, the executor).
// At most `max_connections` are served at once; further connections are closed at once.
// `stats` must outlive every connection task (it counts them).
template <class Spawner>
concept spawner = requires(Spawner& s, vtr::task<void> t) { s.spawn(std::move(t)); };

template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  struct counted {
    static vtr::task<void> run(typename Listener::stream_type s, Timers& t, buffer_pool& cp,
                               buffer_pool& rp, Handler& h, const server_config& cfg,
                               server_stats& st, io::cancel_token stop) {
      co_await serve_connection(std::move(s), t, cp, rp, h, cfg, st, stop);
      --st.active;
    }
  };
  while (!stop.requested()) {
    auto s = co_await l.accept(stop);
    if (!s) {
      if (s.error() == io::error::canceled)
        co_return;
      continue;
    }
    if (stats.active >= max_connections) {
      ++stats.rejected_connections;
      s->close();
      continue;
    }
    // Responses are written whole, so Nagle only delays them (decision 0022); streams
    // that expose the option get it turned off.
    if constexpr (requires { s->set_nodelay(true); })
      s->set_nodelay(true);
    ++stats.active;
    sp.spawn(counted::run(std::move(*s), t, conn_pool, resp_pool, h, cfg, stats, stop));
  }
}

} // namespace vtr::http
