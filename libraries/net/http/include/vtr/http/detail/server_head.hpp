// The request side of a connection (http::connection's reads, the request head, and the
// buffered and streamed requests). Part of server.hpp, which includes it after the class;
// included first, it includes server.hpp.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

// Reads more input into `in` (appending) until the phase's deadline.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::read_more(vtr::lease& in, read_phase& ph,
                                                            io::cancel_token stop)
    -> vtr::task<read_result> {
  if (in.tailroom() == 0)
    co_return read_result::failed;
  if (!ph.arm()) {
    // Without its deadline a read could wait forever (a slow sender): fail it instead.
    ++stats_->timer_failures;
    co_return read_result::failed;
  }
  auto c = co_await s_->read(std::move(in), ph.token());
  in = std::move(c.buffer);
  if (!c.status) {
    if (c.status.error() == io::error::canceled && !stop.requested())
      co_return read_result::timeout;
    co_return read_result::failed;
  }
  co_return *c.status == 0 ? read_result::eof : read_result::data;
}

// Serves one request from `in` (which may already hold pipelined bytes). Returns whether
// the connection stays open. Its frame comes from run()'s single-instance pool.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool>
connection<Stream, Timers, Handler, Frames>::one_request(std::allocator_arg_t, request_frames&,
                                                         vtr::lease& in, io::cancel_token stop) {
  head_parser parser;
  request_head head;
  const limits& lim = cfg_->limits;
  // Wait for the first byte under the idle timeout, the rest of the head under the head
  // timeout.
  read_phase head_phase = phase(t_->now() + cfg_->idle_timeout, stop);
  if (in.size() == 0) {
    in.clear();
    const auto r = co_await read_more(in, head_phase, stop);
    if (r != read_result::data)
      co_return false;
  } else {
    ++stats_->pipelined;
  }
  head_phase.restart(t_->now() + cfg_->head_timeout);
  head_state hs;
  while ((hs = parser.feed(chars(in), lim, head)) == head_state::incomplete) {
    if (in.tailroom() == 0) {
      co_await send_error(431, "request head too large");
      co_return false;
    }
    const auto r = co_await read_more(in, head_phase, stop);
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
  if constexpr (streaming)
    co_return co_await stream_request(in, parser.head_size(), head, stop);
  else
    co_return co_await buffered_request(in, parser.head_size(), head, stop);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::buffered_request(
    vtr::lease& in, std::size_t head_size, request_head& head, io::cancel_token stop) {
  const limits& lim = cfg_->limits;
  // Body. The head and decoded body (then trailers) stay contiguous in `in`.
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
    read_phase body_phase = phase(body_deadline, stop);
    while (in.size() < head_size + head.content_length) {
      const auto r = co_await read_more(in, body_phase, stop);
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
    read_phase body_phase = phase(body_deadline, stop);
    std::size_t raw = head_size; // next undecoded byte
    std::size_t trailer = 0;     // trailer bytes kept after the body
    for (;;) {
      auto* base = reinterpret_cast<char*>(in.bytes().data());
      auto res = dec.feed({base + raw, in.size() - raw}, lim);
      // Move decoded bytes down to directly follow the previous decoded data, and
      // trailer bytes behind them (trailers only follow the last data).
      std::memmove(base + head_size + body_size, base + raw, res.produced);
      body_size += res.produced;
      if (res.trailer_size) {
        std::memmove(base + head_size + body_size + trailer, base + raw + res.trailer_from,
                     res.trailer_size);
        trailer += res.trailer_size;
      }
      raw += res.consumed;
      if (res.failed) {
        ++stats_->bad_requests;
        co_await send_error(dec.error().status, dec.error().reason);
        co_return false;
      }
      // Compact: drop the consumed raw bytes between what is kept and the rest.
      const std::size_t keep_from = head_size + body_size + trailer;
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
      const auto r = co_await read_more(in, body_phase, stop);
      if (r == read_result::timeout) {
        ++stats_->timeouts;
        co_await send_error(408, "request body timeout");
        co_return false;
      }
      if (r != read_result::data)
        co_return false;
    }
    parse_error e;
    if (!parse_trailers(
            {reinterpret_cast<const char*>(in.bytes().data()) + head_size + body_size, trailer},
            lim, head, e)) {
      ++stats_->bad_requests;
      co_await send_error(e.status, e.reason);
      co_return false;
    }
    consumed = raw;
  }
  ++stats_->requests;

  // Handler and response. What the connection needs from the head is read first: a
  // detached buffer takes the head with it.
  vtr::lease out = resp_pool_->try_acquire(response::header_room);
  if (out.empty()) {
    co_await send_error(503, "no response buffer", &in); // the request is done with `in`
    co_return false;
  }
  const bool is_head = head.method == "HEAD";
  const bool keep_alive = head.keep_alive && !last_;
  response rs(out);
  detail::detach_state ds{&in, conn_pool_, head_size, body_size, consumed};
  {
    const request rq{head, in.bytes().subspan(head_size, body_size), &ds};
    (*h_)(rq, rs);
  }
  const bool keep = keep_alive && !rs.close;
  const std::uint64_t length = rs.body_size();
  const bool no_body = is_head || rs.empty_content();
  if (rs.forwarded_ || no_body)
    out.clear(out.headroom()); // fields describe the body that GET would send
  const bool bad_status = !rs.valid_status();
  if (bad_status || !write_head(out, rs, body_kind::length, length, keep)) {
    // A status outside 200 to 599, or fields that do not fit the head's room: say so
    // rather than drop the connection without a word. The response buffer goes back
    // first, for the error. One await for both: Clang places an elided callee frame
    // in the caller's frame per call site, and frames have size classes.
    ++(bad_status ? stats_->invalid_status : stats_->oversized_heads);
    rs.forwarded_.release();
    out = {};
    co_await send_error(500, bad_status ? "invalid response status" : "response head too large",
                        &in);
    co_return false;
  }
  if (rs.forwarded_ && !no_body && rs.forwarded_.size()) {
    // One send when the head fits in front of the forwarded body (its buffer's room
    // before the body: the request head it came with), or the body behind the head.
    vtr::lease body = std::move(rs.forwarded_.l_);
    bool ok = true;
    if (body.headroom() >= out.size()) {
      std::memcpy(body.prepend(out.size()).data(), out.bytes().data(), out.size());
      out = {};
      ok = co_await send(std::move(body), last_write(keep));
    } else if (out.tailroom() >= body.size()) {
      std::memcpy(out.append(body.size()).data(), body.bytes().data(), body.size());
      body = {};
      ok = co_await send(std::move(out), last_write(keep));
    } else {
      ok = co_await send(std::move(out)) && co_await send(std::move(body), last_write(keep));
    }
    rs.forwarded_.release();
    if (!ok)
      co_return false;
  } else if (keep && !ds.detached && !stop.requested() &&
             next_request_complete({reinterpret_cast<const char*>(in.bytes().data()) + consumed,
                                    in.size() - consumed}) &&
             try_hold(out)) {
    // held: it leaves with the next response
  } else if (!co_await send(std::move(out), last_write(keep))) {
    rs.forwarded_.release();
    co_return false;
  }
  rs.forwarded_.release();

  // Keep pipelined bytes, drop this request's (a detached buffer already left only them).
  if (!ds.detached) {
    const std::size_t rest = in.size() - consumed;
    if (rest)
      std::memmove(in.bytes().data(), in.bytes().data() + consumed, rest);
    in.trim_back(static_cast<std::uint32_t>(consumed));
  }
  co_return keep;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::stream_request(vtr::lease& in,
                                                                            std::size_t head_size,
                                                                            request_head& head,
                                                                            io::cancel_token stop) {
  ++stats_->requests;
  ++stats_->streamed;
  body_reader body(this, &in, head_size, &head, t_->now() + cfg_->body_timeout, stop);
  response_stream out(this, head.method == "HEAD", head.version_minor == 0);
  out.keep_ = head.keep_alive && !last_;
  co_await h_->stream(head, body, out);
  if (out.invalid_status_ || out.head_failed_) { // one await site (see buffered requests)
    ++(out.invalid_status_ ? stats_->invalid_status : stats_->oversized_heads);
    co_await send_error(500, out.invalid_status_ ? "invalid response status"
                                                 : "response head too large");
    co_return false;
  }
  // The handler may stop reading early: the rest of the body is read and discarded so the
  // next request can be found, unless the client still waits for 100 Continue (then it
  // never sent the body and the connection closes). A failed body is answered here if
  // the response has not started.
  bool keep = !out.failed_;
  if (body.error_) {
    keep = false;
    if (body.status_ && !out.started()) {
      ++stats_->bad_requests;
      co_await send_error(body.status_, body.why_);
      co_return false;
    }
  } else if (!body.done()) {
    if (head.expect_continue && !body.continued_ && in.size() == head_size) {
      keep = false;
    } else {
      body.continued_ = true;
      for (;;) {
        auto piece = co_await body.read();
        if (!piece) {
          keep = false;
          break;
        }
        if (piece->empty())
          break;
      }
    }
  }
  if (!keep)
    out.keep_ = false; // said in the head when it has not gone out yet
  if (!out.finished_)
    keep &= co_await out.finish();
  keep &= out.keep();
  if (!keep)
    co_return false;
  body.compact(); // only the pipelined rest remains behind the head and trailers
  const std::size_t used = body.raw_;
  const std::size_t rest = in.size() - used;
  if (rest)
    std::memmove(in.bytes().data(), in.bytes().data() + used, rest);
  in.trim_back(static_cast<std::uint32_t>(used));
  co_return true;
}

} // namespace vtr::http
