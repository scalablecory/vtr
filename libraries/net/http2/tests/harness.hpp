// Test helpers for the HTTP/2 core: a scripted peer that builds frames, and an endpoint
// that feeds them to a connection and parses what it writes back.
#pragma once

#include <string>
#include <vector>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/hpack.hpp>

namespace h2t {

using namespace vtr::http2;
using vtr::http::field;

struct frame {
  frame_header h;
  std::vector<std::byte> payload;
  [[nodiscard]] std::uint32_t u32(std::size_t at = 0) const {
    return read_u32(payload.data() + at);
  }
  [[nodiscard]] error_code code() const {
    return static_cast<error_code>(h.type == frame_type::goaway ? u32(4) : u32(0));
  }
};

inline std::vector<frame> parse_frames(std::span<const std::byte> b) {
  std::vector<frame> out;
  std::size_t at = 0;
  if (b.size() >= client_preface.size() &&
      std::string_view(reinterpret_cast<const char*>(b.data()), client_preface.size()) ==
          client_preface)
    at = client_preface.size();
  while (b.size() - at >= frame_header_size) {
    frame f;
    f.h = read_frame_header(b.data() + at);
    at += frame_header_size;
    f.payload.assign(b.begin() + static_cast<std::ptrdiff_t>(at),
                     b.begin() + static_cast<std::ptrdiff_t>(at + f.h.length));
    at += f.h.length;
    out.push_back(std::move(f));
  }
  return out;
}

// The scripted side: frames appended to `bytes`, field blocks from its own HPACK encoder.
struct peer {
  std::vector<std::byte> bytes;
  char table_bytes[4096];
  hpack::dynamic_table::slot slots[128];
  hpack::dynamic_table table{table_bytes, slots, 4096};
  hpack::encoder enc{&table};

  void raw(std::string_view s) {
    for (char c : s)
      bytes.push_back(static_cast<std::byte>(c));
  }
  void frame_of(frame_type t, std::uint8_t fl, std::uint32_t stream,
                std::span<const std::byte> payload) {
    std::byte h[9];
    write_frame_header(h, {static_cast<std::uint32_t>(payload.size()), t, fl, stream});
    bytes.insert(bytes.end(), h, h + 9);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
  }
  void frame_of(std::uint8_t t, std::uint8_t fl, std::uint32_t stream,
                std::vector<std::byte> payload) {
    frame_of(static_cast<frame_type>(t), fl, stream, payload);
  }
  void preface() { raw(client_preface); }
  void settings(std::initializer_list<setting> s = {}) {
    std::vector<std::byte> p;
    for (auto x : s) {
      p.push_back(static_cast<std::byte>(static_cast<std::uint16_t>(x.id) >> 8));
      p.push_back(static_cast<std::byte>(static_cast<std::uint16_t>(x.id)));
      std::byte v[4];
      write_u32(v, x.value);
      p.insert(p.end(), v, v + 4);
    }
    frame_of(frame_type::settings, 0, 0, p);
  }
  void settings_ack() { frame_of(frame_type::settings, flags::ack, 0, {}); }
  std::vector<std::byte> block(std::span<const field> f) {
    std::size_t size = hpack::encoder::max_begin_size;
    for (const auto& x : f)
      size += hpack::encoder::max_field_size(x.name, x.value);
    std::vector<std::byte> b(size);
    std::size_t n = enc.begin_block(b.data());
    for (const auto& x : f)
      n += enc.encode(b.data() + n, x.name, x.value, hpack::indexing::without);
    b.resize(n);
    return b;
  }
  std::vector<std::byte> block(std::initializer_list<field> f) {
    return block(std::span<const field>(f.begin(), f.size()));
  }
  void headers(std::uint32_t stream, std::initializer_list<field> f, bool end_stream = true,
               std::uint8_t extra = 0) {
    headers(stream, std::span<const field>(f.begin(), f.size()), end_stream, extra);
  }
  void headers(std::uint32_t stream, std::span<const field> f, bool end_stream = true,
               std::uint8_t extra = 0) {
    frame_of(frame_type::headers,
             static_cast<std::uint8_t>(flags::end_headers | (end_stream ? flags::end_stream : 0) |
                                       extra),
             stream, block(f));
  }
  void get(std::uint32_t stream, std::string_view path = "/", bool end_stream = true) {
    headers(stream,
            {{":method", "GET"}, {":scheme", "http"}, {":authority", "example"}, {":path", path}},
            end_stream);
  }
  void data(std::uint32_t stream, std::string_view s, bool end_stream = false) {
    frame_of(frame_type::data, end_stream ? flags::end_stream : 0, stream,
             std::as_bytes(std::span(s.data(), s.size())));
  }
  void u32_frame(frame_type t, std::uint32_t stream, std::uint32_t v, std::uint8_t fl = 0) {
    std::byte p[4];
    write_u32(p, v);
    frame_of(t, fl, stream, p);
  }
  void window_update(std::uint32_t stream, std::uint32_t inc) {
    u32_frame(frame_type::window_update, stream, inc);
  }
  void rst(std::uint32_t stream, error_code e) {
    u32_frame(frame_type::rst_stream, stream, static_cast<std::uint32_t>(e));
  }
  void ping(std::uint8_t fill = 1, bool ack = false) {
    std::byte p[8];
    for (auto& b : p)
      b = static_cast<std::byte>(fill);
    frame_of(frame_type::ping, ack ? flags::ack : 0, 0, p);
  }
  void priority(std::uint32_t stream, std::uint32_t dep, std::size_t len = 5) {
    std::vector<std::byte> p(len);
    if (len >= 4)
      write_u32(p.data(), dep);
    frame_of(frame_type::priority, 0, stream, p);
  }
  void priority_update(std::uint32_t frame_stream, std::uint32_t id, std::string_view v) {
    std::vector<std::byte> p(4);
    write_u32(p.data(), id);
    for (char c : v)
      p.push_back(static_cast<std::byte>(c));
    frame_of(frame_type::priority_update, 0, frame_stream, p);
  }
  void goaway(std::uint32_t last, error_code e) {
    std::byte p[8];
    write_u32(p, last);
    write_u32(p + 4, static_cast<std::uint32_t>(e));
    frame_of(frame_type::goaway, 0, 0, p);
  }
};

// The endpoint under test.
template <class Storage = connection_storage<8>>
struct endpoint {
  explicit endpoint(role r = role::server) : endpoint(make(r)) {}
  explicit endpoint(const config& k) : cfg(k), c(cfg, st.view(), counts) {}
  // With the view changed by `edit` (its decoder's memory, fewer resets).
  template <class Edit>
  endpoint(const config& k, Edit edit) : cfg(k), c(cfg, edited(st.view(), edit), counts) {}
  template <class Edit>
  static storage_view edited(storage_view v, Edit edit) {
    edit(v);
    return v;
  }
  static config make(role r) {
    config k;
    k.side = r;
    return k;
  }
  config cfg;
  Storage st;
  vtr::http2::stats counts;
  connection c;
  std::vector<event> events;
  std::vector<std::byte> in; // what has not been consumed
  // Nonzero: the caller's buffer holds this many octets, so receive sees at most that many
  // and is told when they fill it (in_full); zero: it sees every octet fed.
  std::size_t buffer = 0;
  std::size_t control_stops = 0; // receive() stopped for owed answers (control_due)

  // Feeds bytes; collects events until the input is consumed (or the connection fails).
  std::vector<event>& feed(std::span<const std::byte> b) {
    in.insert(in.end(), b.begin(), b.end());
    events.clear();
    for (;;) {
      const std::size_t seen = buffer != 0 && buffer < in.size() ? buffer : in.size();
      auto r = c.receive(std::span(in).first(seen), buffer != 0 && seen == buffer);
      // DATA spans point into `in`: keep a copy of the payload alive for the checks.
      if (r.ev.kind == event_kind::data)
        data.emplace_back(reinterpret_cast<const char*>(r.ev.data.data()), r.ev.data.size());
      if (r.ev.kind == event_kind::headers) {
        std::vector<std::string> fl;
        for (auto& f : r.ev.fields)
          fl.push_back(std::string(f.name) + ": " + std::string(f.value));
        fields.push_back(fl);
        heads.push_back({std::string(r.ev.method), std::string(r.ev.path),
                         std::string(r.ev.authority), std::string(r.ev.scheme)});
      }
      in.erase(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(r.consumed));
      if (r.control_due) { // owed answers at a bound: this endpoint never writes, so the
        ++control_stops;   // next receive() takes the frame
        continue;
      }
      if (r.ev.kind == event_kind::none && (r.consumed == 0 || seen == in.size() + r.consumed))
        break; // nothing taken, or all of the input seen (a buffer refills from the rest)
      if (r.ev.kind == event_kind::none)
        continue;
      events.push_back(r.ev);
      if (c.failed())
        break;
    }
    return events;
  }
  std::vector<event>& feed(peer& p) {
    auto& e = feed(p.bytes);
    p.bytes.clear();
    return e;
  }
  // What the endpoint writes now (control frames).
  std::vector<frame> out() {
    std::vector<std::byte> b(1 << 16);
    const std::size_t n = c.write_control(b);
    b.resize(n);
    return parse_frames(b);
  }
  std::vector<std::string> data;
  std::vector<std::vector<std::string>> fields;
  std::vector<std::vector<std::string>> heads;
};

inline bool has(const std::vector<frame>& f, frame_type t, std::uint32_t stream = 0xffffffff) {
  for (auto& x : f)
    if (x.h.type == t && (stream == 0xffffffff || x.h.stream == stream))
      return true;
  return false;
}
inline const frame* find(const std::vector<frame>& f, frame_type t) {
  for (auto& x : f)
    if (x.h.type == t)
      return &x;
  return nullptr;
}

} // namespace h2t
