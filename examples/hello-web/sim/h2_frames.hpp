// An HTTP/2 client over TLS for the hello-web twins that read what http2::client does not
// show: every frame the server sends, raw (an ALTSVC frame, a RST_STREAM), after requests the
// test chooses, those an http2::connection writes and frames the test wrote itself (a field
// HTTP/2 forbids, which the connection would refuse to encode). Host 2 is the application, as
// in every hello-web twin; the TLS client's state is tls_client.hpp's.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/frame.hpp>
#include <vtr/io/stream_util.hpp>

#include "tls_client.hpp"

namespace hello_tls {

// A frame the server sent, its payload copied.
struct h2_frame {
  http2::frame_type type;
  std::uint8_t flags;
  std::uint32_t stream;
  std::string payload;
};

// A GET the client's connection writes: its :authority, :path and fields.
struct h2_get {
  h2_get(std::string at = "vtr.local", std::string target = "/", std::vector<http::field> with = {})
      : authority(std::move(at)), path(std::move(target)), fields(std::move(with)) {}
  std::string authority;
  std::string path;
  std::vector<http::field> fields;
};

// What one connection saw: whether the handshake completed with ALPN "h2", and the frames.
struct h2_seen {
  bool h2 = false;
  std::vector<h2_frame> frames;

  // The payloads of the frames of `type` on `stream`.
  [[nodiscard]] std::vector<std::string> payloads(http2::frame_type type,
                                                  std::uint32_t stream) const {
    std::vector<std::string> out;
    for (const h2_frame& f : frames)
      if (f.type == type && f.stream == stream)
        out.push_back(f.payload);
    return out;
  }
  // The index of the first frame of `type` on `stream`, or frames.size().
  [[nodiscard]] std::size_t first(http2::frame_type type, std::uint32_t stream) const {
    for (std::size_t i = 0; i < frames.size(); ++i)
      if (frames[i].type == type && frames[i].stream == stream)
        return i;
    return frames.size();
  }
};

// An ALTSVC payload (RFC 7838 4) as "origin|value".
inline std::string altsvc_text(const std::string& payload) {
  if (payload.size() < 2)
    return "short";
  const std::size_t length = static_cast<std::size_t>(static_cast<unsigned char>(payload[0])) << 8 |
                             static_cast<unsigned char>(payload[1]);
  if (payload.size() < 2 + length)
    return "short";
  return payload.substr(2, length) + "|" + payload.substr(2 + length);
}

// A frame of four bytes: RST_STREAM or WINDOW_UPDATE.
using small_frame = std::array<std::byte, http2::frame_header_size + 4>;
template <class Stream>
task<bool> sends(Stream& to, small_frame& frame) {
  vtr::lease bytes = vtr::lease::borrow(std::span(frame));
  bytes.commit(static_cast<std::uint32_t>(frame.size()));
  const auto sent = co_await io::write_all(to, std::move(bytes), io::cancel_token{}, io::flush);
  co_return sent.status.has_value();
}

// Opens a TLS connection to `to` with ALPN "h2", sends `gets` (streams 1, 3, ...) then `raw`
// (whole frames, on the stream IDs after them), and records every frame the server sends
// until `streams` streams have ended (END_STREAM or RST_STREAM), a GOAWAY, or the server's
// close. `stream_window` is the client's SETTINGS_INITIAL_WINDOW_SIZE; it returns none of
// what it receives to any window, unless `reopen`: then a stream whose DATA has spent its
// window gets one WINDOW_UPDATE of `reopen` bytes, once. With `reset_first` it resets stream 1
// (CANCEL) as that one's first DATA arrives, once.
template <class Tls, class Endpoint>
task<void> h2_frames(net::stack& client, Tls& tls_side, Endpoint to, std::vector<h2_get> gets,
                     std::string raw, std::size_t streams, h2_seen* out,
                     std::uint32_t stream_window = http2::default_window, std::uint32_t reopen = 0,
                     bool reset_first = false) {
  static constexpr std::string_view alpn[] = {"h2"};
  auto s = co_await connect_to(client, to);
  if (!s)
    co_return;
  tls_side.cfg.alpn = alpn;
  using conn_type = typename Tls::connection;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, stream_to<Endpoint>> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  const bool shaken = co_await handshake(state);
  out->h2 = shaken && conn.alpn() == "h2";
  if (out->h2) {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    http2::config cfg;
    cfg.side = http2::role::client;
    cfg.initial_window_size = stream_window;
    http2::stats st;
    auto store = std::make_unique<http2::connection_storage<>>();
    http2::connection c(cfg, store->view(), st);
    std::vector<std::byte> sent(65536), in(65536);
    std::size_t used = c.write_control(sent); // the preface and SETTINGS
    for (const h2_get& g : gets) {
      const http::field pseudo[] = {
          {":method", "GET"}, {":scheme", "https"}, {":path", g.path}, {":authority", g.authority}};
      std::uint32_t id = 0;
      auto w = c.write_request({pseudo, {}, g.fields}, true, std::span(sent).subspan(used), id);
      if (!w)
        co_return;
      used += *w;
    }
    for (char ch : raw)
      sent[used++] = static_cast<std::byte>(ch);
    vtr::lease bytes = vtr::lease::borrow(std::span(sent.data(), used));
    bytes.commit(static_cast<std::uint32_t>(used));
    const auto sent_all =
        co_await io::write_all(hs, std::move(bytes), io::cancel_token{}, io::flush);
    bool open = sent_all.status.has_value();
    std::size_t have = 0, ended = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> data_of; // each stream's DATA bytes
    std::vector<std::uint32_t> reopened;
    small_frame small{};
    while (open && ended < streams) {
      auto r =
          co_await hs.read(vtr::lease::borrow(std::span(in).subspan(have)), io::cancel_token{});
      if (!r.status || *r.status == 0)
        break;
      have += *r.status;
      while (have >= http2::frame_header_size) {
        const http2::frame_header head = http2::read_frame_header(in.data());
        const std::size_t size = http2::frame_header_size + head.length;
        if (have < size)
          break;
        out->frames.push_back(
            {head.type, head.flags, head.stream,
             std::string(reinterpret_cast<const char*>(in.data()) + http2::frame_header_size,
                         head.length)});
        const bool data = head.type == http2::frame_type::data;
        const bool carries = data || head.type == http2::frame_type::headers;
        if (head.stream != 0 && ((carries && (head.flags & http2::flags::end_stream)) ||
                                 head.type == http2::frame_type::rst_stream))
          ++ended;
        if (head.type == http2::frame_type::goaway)
          open = false;
        std::memmove(in.data(), in.data() + size, have - size);
        have -= size;
        if (reset_first && data && head.stream == 1) {
          reset_first = false;
          (void)http2::write_rst_stream(small.data(), 1, http2::error_code::cancel);
          open = co_await sends(hs, small);
        }
        if (reopen == 0 || !data)
          continue;
        auto it = std::find_if(data_of.begin(), data_of.end(),
                               [&](const auto& seen) { return seen.first == head.stream; });
        if (it == data_of.end())
          it = data_of.insert(data_of.end(), {head.stream, 0});
        it->second += head.length;
        if (it->second < stream_window ||
            std::find(reopened.begin(), reopened.end(), head.stream) != reopened.end())
          continue;
        reopened.push_back(head.stream);
        (void)http2::write_window_update(small.data(), head.stream, reopen);
        open = co_await sends(hs, small);
      }
    }
  }
  state.close();
  co_await state.quiesce();
}

} // namespace hello_tls
