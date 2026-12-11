// The HTTP/2 connection state machine (RFC 9113; priorities RFC 9218). See connection.hpp.
#include <algorithm>
#include <cstring>
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

namespace {

constexpr bool upper(char c) noexcept { return c >= 'A' && c <= 'Z'; }

// RFC 9113 8.2.1: a regular field name is a token (RFC 9110 5.1) without uppercase.
bool valid_name(std::string_view n) noexcept {
  if (n.empty())
    return false;
  for (char c : n)
    if (!http::is_tchar(c) || upper(c))
      return false;
  return true;
}

// RFC 9113 8.2.1: no NUL, CR or LF; no leading or trailing SP or HTAB.
bool valid_value(std::string_view v) noexcept {
  for (char c : v)
    if (c == '\0' || c == '\r' || c == '\n')
      return false;
  if (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.back() == ' ' || v.back() == '\t'))
    return false;
  return true;
}

// Visible ASCII only (the :path, :authority and :scheme of a request).
bool visible(std::string_view v) noexcept {
  for (char c : v)
    if (c <= 0x20 || c >= 0x7f)
      return false;
  return true;
}

bool token(std::string_view v) noexcept {
  if (v.empty())
    return false;
  for (char c : v)
    if (!http::is_tchar(c))
      return false;
  return true;
}

// RFC 9113 8.2.2: fields that are connection-specific in HTTP/1.1.
bool connection_specific(std::string_view n) noexcept {
  return n == "connection" || n == "proxy-connection" || n == "keep-alive" ||
         n == "transfer-encoding" || n == "upgrade";
}

// A Content-Length value: digits only, no overflow.
bool parse_length(std::string_view v, std::uint64_t& out) noexcept {
  if (v.empty() || v.size() > 19)
    return false;
  std::uint64_t x = 0;
  for (char c : v) {
    if (c < '0' || c > '9')
      return false;
    x = x * 10 + static_cast<std::uint64_t>(c - '0');
  }
  out = x;
  return true;
}

// Checks the regular fields from `from`, and reads Content-Length (repeats must agree).
// Returns false for a malformed list.
bool check_fields(std::span<http::field> f, std::size_t from, stream_slot& s, bool request,
                  std::string_view* host, priority* prio) noexcept {
  for (std::size_t i = from; i < f.size(); ++i) {
    const http::field& x = f[i];
    if (!valid_name(x.name) || !valid_value(x.value) || connection_specific(x.name))
      return false;
    if (request && x.name == "te" && x.value != "trailers")
      return false;
    if (x.name == "content-length") {
      std::uint64_t v = 0;
      if (!parse_length(x.value, v) || (s.has_content_length && v != s.content_length))
        return false;
      s.has_content_length = true;
      s.content_length = v;
    } else if (host && x.name == "host") {
      if (!host->empty() && *host != x.value)
        return false;
      *host = x.value;
    } else if (prio && x.name == "priority") {
      *prio = parse_priority(x.value);
    }
  }
  return true;
}

} // namespace

connection::connection(const config& cfg, storage_view st, stats& s) noexcept
    : cfg_(&cfg), st_(st), stats_(&s), dec_table_(st.decoder_table, st.decoder_slots, 4096),
      enc_table_(st.encoder_table, st.encoder_slots, 4096), dec_(dec_table_, 4096),
      enc_(st.encoder_table.empty() ? nullptr : &enc_table_),
      next_local_stream_(cfg.side == role::client ? 1 : 2), reset_left_(cfg.reset_budget),
      control_left_(cfg.control_frame_budget) {
  for (auto& x : st_.streams)
    x = {};
  if (cfg.connection_window > default_window) {
    conn_window_owed_ = true;
    conn_recv_ = cfg.connection_window;
  }
  preface_done_ = cfg.side == role::client; // only a server reads a preface
}

// --- stream table -----------------------------------------------------------------------

stream_slot* connection::slot(std::uint32_t id) noexcept {
  if (id == 0)
    return nullptr;
  for (auto& s : st_.streams)
    if (s.id == id)
      return &s;
  return nullptr;
}

const stream_slot* connection::find(std::uint32_t id) const noexcept {
  if (id == 0)
    return nullptr;
  for (const auto& s : st_.streams)
    if (s.id == id && s.state != stream_state::idle_prioritized)
      return &s;
  return nullptr;
}

stream_slot* connection::new_slot(std::uint32_t id) noexcept {
  for (auto& s : st_.streams)
    if (s.id == 0) {
      s = {};
      s.id = id;
      return &s;
    }
  return nullptr;
}

void connection::close(stream_slot& s) noexcept {
  closed_[closed_at_] = s.id;
  closed_at_ = (closed_at_ + 1) % recent_resets;
  if (cfg_->side == role::server && s.response_done) {
    // A stream finished normally earns back one reset (decision 0048).
    if (reset_left_ < cfg_->reset_budget)
      ++reset_left_;
    progress();
  }
  s = {};
}

std::uint32_t connection::active_streams() const noexcept {
  std::uint32_t n = 0;
  for (const auto& s : st_.streams)
    n += s.id != 0 && s.state != stream_state::idle_prioritized ? 1 : 0;
  return n;
}

std::int64_t connection::send_window(std::uint32_t stream) const noexcept {
  const stream_slot* s = find(stream);
  if (!s)
    return 0;
  return std::min(conn_send_, s->send_window);
}

bool connection::peer_initiated(std::uint32_t id) const noexcept {
  return (id % 2 == 1) == (cfg_->side == role::server);
}

bool connection::idle(std::uint32_t id) const noexcept {
  return peer_initiated(id) ? id > last_peer_stream_ : id >= next_local_stream_;
}

bool connection::recently_reset(std::uint32_t id) const noexcept {
  return std::find(recent_.begin(), recent_.end(), id) != recent_.end();
}

void connection::remember_reset(std::uint32_t id) noexcept {
  recent_[recent_at_] = id;
  recent_at_ = (recent_at_ + 1) % recent_resets;
}

void connection::end_remote(stream_slot& s) noexcept {
  if (s.state == stream_state::half_closed_local)
    close(s);
  else
    s.state = stream_state::half_closed_remote;
}

void connection::end_local(stream_slot& s) noexcept {
  s.pending = 0;
  s.want_end = false;
  if (s.state == stream_state::half_closed_remote) {
    s.response_done = true;
    close(s);
  } else {
    s.state = stream_state::half_closed_local;
  }
}

// --- errors -----------------------------------------------------------------------------

event connection::fail(error_code e) noexcept {
  if (!failed_) {
    failed_ = true;
    goaway_owed_ = true;
    goaway_code_ = e;
    // A second GOAWAY never raises the last stream of the first (6.8).
    goaway_last_ = goaway_sent_ ? std::min(goaway_last_, last_peer_stream_) : last_peer_stream_;
    ++stats_->connection_errors;
  }
  in_block_ = false;
  event ev;
  ev.kind = event_kind::connection_error;
  ev.code = e;
  return ev;
}

bool connection::queue_reset(std::uint32_t id, error_code e) noexcept {
  if (resets_owed_ == max_resets_owed)
    return false;
  resets_[resets_owed_++] = {id, e};
  ++stats_->resets_sent;
  return true;
}

event connection::stream_fail(std::uint32_t id, error_code e) noexcept {
  ++stats_->stream_errors;
  if (stream_slot* s = slot(id))
    *s = {};
  remember_reset(id);
  if (!queue_reset(id, e)) {
    ++stats_->reset_floods;
    return fail(error_code::enhance_your_calm);
  }
  event ev;
  ev.kind = event_kind::stream_error;
  ev.stream = id;
  ev.code = e;
  return ev;
}

bool connection::spend_control() noexcept {
  if (control_left_ == 0) {
    ++stats_->control_floods;
    return false;
  }
  --control_left_;
  return true;
}

// --- input ------------------------------------------------------------------------------

receive_result connection::receive(std::span<const std::byte> in) noexcept {
  receive_result r;
  for (;;) {
    if (failed_)
      return r;
    const std::span<const std::byte> rest = in.subspan(r.consumed);
    if (!preface_done_) {
      const std::size_t k = std::min(rest.size(), client_preface.size());
      for (std::size_t i = 0; i < k; ++i)
        if (static_cast<char>(rest[i]) != client_preface[i]) {
          r.ev = fail(error_code::protocol_error);
          return r;
        }
      if (k < client_preface.size())
        return r;
      r.consumed += client_preface.size();
      preface_done_ = true;
      continue;
    }
    if (rest.size() < frame_header_size)
      return r;
    const frame_header h = read_frame_header(rest.data());
    if (h.length > cfg_->max_frame_size) {
      r.ev = fail(error_code::frame_size_error);
      return r;
    }
    if (rest.size() < frame_header_size + h.length)
      return r;
    r.consumed += frame_header_size + h.length;
    ++stats_->frames_received;
    r.ev = on_frame(h, rest.subspan(frame_header_size, h.length));
    if (r.ev.kind != event_kind::none)
      return r;
  }
}

event connection::on_frame(const frame_header& h, std::span<const std::byte> p) noexcept {
  // The peer's preface ends with a SETTINGS frame (3.4).
  if (!settings_received_ && (h.type != frame_type::settings || (h.flags & flags::ack)))
    return fail(error_code::protocol_error);
  // A field block is contiguous: only its CONTINUATION frames may follow (6.10).
  if (in_block_ && h.type != frame_type::continuation)
    return fail(error_code::protocol_error);
  switch (h.type) {
  case frame_type::data:
    return on_data(h, p);
  case frame_type::headers:
    return on_headers(h, p);
  case frame_type::priority:
    return on_priority(h, p);
  case frame_type::rst_stream:
    return on_rst_stream(h, p);
  case frame_type::settings:
    return on_settings(h, p);
  case frame_type::push_promise:
    // A server never receives one; a client disabled push (SETTINGS_ENABLE_PUSH = 0).
    return fail(error_code::protocol_error);
  case frame_type::ping:
    return on_ping(h, p);
  case frame_type::goaway:
    return on_goaway(h, p);
  case frame_type::window_update:
    return on_window_update(h, p);
  case frame_type::continuation:
    return on_continuation(h, p);
  case frame_type::priority_update:
    return on_priority_update(h, p);
  }
  // Unknown types are ignored (4.1, 5.5).
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::on_data(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  std::span<const std::byte> data = p;
  if (h.flags & flags::padded) {
    if (p.empty())
      return fail(error_code::frame_size_error);
    const auto pad = static_cast<std::uint8_t>(p[0]);
    if (pad >= p.size())
      return fail(error_code::protocol_error); // 6.1
    data = p.subspan(1, p.size() - 1 - pad);
  }
  // The whole payload counts against the connection window, whatever the stream (6.9).
  if (h.length > conn_recv_)
    return fail(error_code::flow_control_error);
  conn_recv_ -= h.length;
  const std::uint32_t overhead = h.length - static_cast<std::uint32_t>(data.size());
  stream_slot* s = slot(h.stream);
  if (!s || s->state == stream_state::idle_prioritized) {
    conn_unacked_ += h.length; // nobody consumes it: return it at once
    if (idle(h.stream))
      return fail(error_code::protocol_error); // 5.1: DATA on an idle stream
    if (recently_reset(h.stream) || (goaway_sent_ && h.stream > goaway_last_)) {
      ++stats_->ignored_frames;
      return {};
    }
    return fail(error_code::stream_closed);
  }
  if (s->state == stream_state::half_closed_remote) {
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::stream_closed); // 5.1
  }
  if (!s->headers_received) { // DATA before the (final) field section: malformed
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::protocol_error);
  }
  if (h.length > s->recv_window) {
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::flow_control_error);
  }
  s->recv_window -= h.length;
  s->recv_unacked += overhead; // padding is returned at once
  conn_unacked_ += overhead;
  s->data_received += data.size();
  const bool end = (h.flags & flags::end_stream) != 0;
  if (s->has_content_length && !s->head_request &&
      (s->data_received > s->content_length || (end && s->data_received != s->content_length))) {
    conn_unacked_ += static_cast<std::uint32_t>(data.size());
    return stream_fail(h.stream, error_code::protocol_error); // 8.1.1
  }
  if (!data.empty() || end)
    progress();
  else if (!spend_control())
    return fail(error_code::enhance_your_calm); // empty DATA frames without END_STREAM
  if (overhead && s->recv_unacked >= local_initial_window_ / 2)
    windows_owed_ = true;
  event ev;
  ev.kind = event_kind::data;
  ev.stream = h.stream;
  ev.end_stream = end;
  ev.data = data;
  if (end)
    end_remote(*s);
  if (data.empty() && !end)
    return {};
  return ev;
}

void connection::consume(std::uint32_t stream, std::size_t n) noexcept {
  conn_unacked_ += static_cast<std::uint32_t>(n);
  stream_slot* s = slot(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_local))
    return; // no more DATA comes on it: no stream WINDOW_UPDATE
  s->recv_unacked += static_cast<std::uint32_t>(n);
  if (s->recv_unacked >= std::max<std::uint32_t>(1, local_initial_window_ / 2))
    windows_owed_ = true;
}

event connection::on_headers(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  std::span<const std::byte> frag = p;
  std::size_t pad = 0;
  if (h.flags & flags::padded) {
    if (frag.empty())
      return fail(error_code::frame_size_error);
    pad = static_cast<std::uint8_t>(frag[0]);
    frag = frag.subspan(1);
  }
  bool self_dependent = false;
  if (h.flags & flags::priority) {
    if (frag.size() < 5)
      return fail(error_code::frame_size_error);
    self_dependent = (read_u32(frag.data()) & 0x7fffffff) == h.stream; // 5.3.1
    frag = frag.subspan(5);
  }
  if (pad > frag.size())
    return fail(error_code::protocol_error); // 6.2
  frag = frag.first(frag.size() - pad);
  if (frag.size() > st_.block.size()) {
    ++stats_->oversized_blocks;
    return fail(error_code::compression_error);
  }
  in_block_ = true;
  block_stream_ = h.stream;
  continuations_ = 0;
  block_end_stream_ = (h.flags & flags::end_stream) != 0;
  block_self_dependent_ = self_dependent;
  if (!frag.empty())
    std::memcpy(st_.block.data(), frag.data(), frag.size());
  block_size_ = static_cast<std::uint32_t>(frag.size());
  if (h.flags & flags::end_headers)
    return on_block();
  return {};
}

event connection::on_continuation(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (!in_block_ || h.stream != block_stream_)
    return fail(error_code::protocol_error); // 6.10
  if (++continuations_ > cfg_->max_continuations) {
    ++stats_->continuation_floods;
    return fail(error_code::enhance_your_calm);
  }
  if (p.size() > st_.block.size() - block_size_) {
    ++stats_->oversized_blocks;
    return fail(error_code::compression_error);
  }
  if (!p.empty())
    std::memcpy(st_.block.data() + block_size_, p.data(), p.size());
  block_size_ += static_cast<std::uint32_t>(p.size());
  if (h.flags & flags::end_headers)
    return on_block();
  return {};
}

event connection::on_block() noexcept {
  in_block_ = false;
  const std::uint32_t id = block_stream_;
  // Every block is decoded, whatever becomes of its stream: the table must stay in step.
  const hpack::decode_output out{st_.decoded, st_.fields, cfg_->max_header_list_size};
  auto d = dec_.decode(st_.block.first(block_size_), out);
  if (!d)
    return fail(error_code::compression_error); // 4.3
  stream_slot* s = slot(id);
  if (cfg_->side == role::server) {
    if (s && s->state != stream_state::idle_prioritized) {
      if (s->state == stream_state::half_closed_remote)
        return stream_fail(id, error_code::stream_closed);
      return trailer_headers(*s, *d);
    }
    if (!s) {
      if (!peer_initiated(id))
        return fail(error_code::protocol_error); // 5.1.1: an even ID from a client
      if (id <= last_peer_stream_) {
        if (recently_reset(id)) {
          ++stats_->ignored_frames;
          return {};
        }
        // 5.1: a stream that ended; 5.1.1: an ID below the last that was never used.
        const bool ended = std::find(closed_.begin(), closed_.end(), id) != closed_.end();
        return fail(ended ? error_code::stream_closed : error_code::protocol_error);
      }
    }
    return request_headers(s, id, *d);
  }
  if (!s || s->state == stream_state::idle_prioritized) {
    if (!peer_initiated(id) && !idle(id) && recently_reset(id)) {
      ++stats_->ignored_frames;
      return {};
    }
    // The server opens no streams (push is disabled); one we never opened is idle.
    if (peer_initiated(id) || idle(id))
      return fail(error_code::protocol_error);
    return fail(error_code::stream_closed);
  }
  if (s->state == stream_state::half_closed_remote)
    return stream_fail(id, error_code::stream_closed);
  if (s->headers_received)
    return trailer_headers(*s, *d);
  return response_headers(*s, *d);
}

bool connection::join_cookies(std::size_t& count) noexcept {
  std::size_t n = 0, total = 0;
  for (std::size_t i = 0; i < count; ++i)
    if (st_.fields[i].name == "cookie") {
      total += st_.fields[i].value.size() + (n ? 2 : 0);
      ++n;
    }
  if (n < 2)
    return true;
  // Join after the decoded fields (the decoder's scratch is free now).
  const auto& f = st_.fields;
  std::size_t used = 0;
  for (std::size_t i = 0; i < count; ++i) {
    for (std::string_view v : {f[i].name, f[i].value})
      if (v.data() >= st_.decoded.data() && v.data() <= st_.decoded.data() + st_.decoded.size())
        used = std::max(used, static_cast<std::size_t>(v.data() - st_.decoded.data()) + v.size());
  }
  if (st_.decoded.size() - used < total)
    return false;
  char* out = st_.decoded.data() + used;
  std::size_t at = 0, first = count, kept = 0;
  for (std::size_t i = 0; i < count; ++i) {
    if (f[i].name == "cookie") {
      if (at) {
        out[at++] = ';';
        out[at++] = ' ';
      }
      std::memcpy(out + at, f[i].value.data(), f[i].value.size());
      at += f[i].value.size();
      if (first == count) {
        first = kept;
        f[kept++] = f[i];
      }
      continue;
    }
    f[kept++] = f[i];
  }
  f[first].value = {out, at};
  count = kept;
  return true;
}

event connection::request_headers(stream_slot* s, std::uint32_t id,
                                  const hpack::decoded& d) noexcept {
  if (id > last_peer_stream_) {
    last_peer_stream_ = id;
    // Opening a stream closes the peer's idle streams below it (5.1.1), prioritized ones too.
    for (auto& x : st_.streams)
      if (x.id != 0 && x.id < id && x.state == stream_state::idle_prioritized)
        x = {};
  }
  if (goaway_sent_ && id > goaway_last_) {
    ++stats_->streams_refused;
    return stream_fail(id, error_code::refused_stream);
  }
  if (block_self_dependent_)
    return stream_fail(id, error_code::protocol_error);
  const bool buffered = s != nullptr; // a PRIORITY_UPDATE arrived first (RFC 9218 7.1)
  const priority update = buffered ? s->prio : priority{};
  if (!s && !(s = new_slot(id))) {
    ++stats_->streams_refused;
    return stream_fail(id, error_code::refused_stream); // 5.1.2
  }
  s->state = stream_state::open;
  s->send_window = peer_initial_window_;
  s->recv_window = local_initial_window_;
  s->headers_received = true;
  ++stats_->streams_opened;
  event ev;
  ev.kind = event_kind::headers;
  ev.stream = id;
  ev.end_stream = block_end_stream_;
  if (d.overflow) {
    ++stats_->too_large_lists;
    ev.too_large = true;
    if (ev.end_stream)
      end_remote(*s);
    progress();
    return ev;
  }
  // Pseudo fields first, each once, only the request ones (8.3, 8.3.1).
  std::span<http::field> f = st_.fields.first(d.count);
  std::size_t pseudo = 0;
  bool has_method = false, has_scheme = false, has_authority = false, has_path = false;
  while (pseudo < f.size() && !f[pseudo].name.empty() && f[pseudo].name[0] == ':') {
    const http::field& x = f[pseudo];
    if (!valid_value(x.value))
      return stream_fail(id, error_code::protocol_error);
    if (x.name == ":method" && !has_method) {
      has_method = true;
      ev.method = x.value;
    } else if (x.name == ":scheme" && !has_scheme) {
      has_scheme = true;
      ev.scheme = x.value;
    } else if (x.name == ":authority" && !has_authority) {
      has_authority = true;
      ev.authority = x.value;
    } else if (x.name == ":path" && !has_path) {
      has_path = true;
      ev.path = x.value;
    } else {
      return stream_fail(id, error_code::protocol_error); // unknown, repeated, or :status
    }
    ++pseudo;
  }
  for (std::size_t i = pseudo; i < f.size(); ++i)
    if (!f[i].name.empty() && f[i].name[0] == ':')
      return stream_fail(id, error_code::protocol_error); // after a regular field
  if (!has_method || !token(ev.method) || !visible(ev.authority) || !visible(ev.path) ||
      !visible(ev.scheme))
    return stream_fail(id, error_code::protocol_error);
  if (ev.method == "CONNECT") {
    // 8.5: :authority only. The extended CONNECT of RFC 8441 is not offered.
    if (has_scheme || has_path || ev.authority.empty())
      return stream_fail(id, error_code::protocol_error);
  } else if (!has_scheme || !has_path || ev.path.empty()) {
    return stream_fail(id, error_code::protocol_error);
  }
  std::string_view host = ev.authority;
  priority prio{};
  if (!check_fields(f, pseudo, *s, true, &host, &prio))
    return stream_fail(id, error_code::protocol_error);
  if (!has_authority)
    ev.authority = host;
  std::size_t count = f.size() - pseudo;
  // The regular fields to the front, then the Cookie crumbs joined.
  for (std::size_t i = 0; i < count; ++i)
    st_.fields[i] = st_.fields[pseudo + i];
  if (!join_cookies(count)) {
    ++stats_->too_large_lists;
    ev.too_large = true;
    count = 0;
  }
  s->prio = buffered ? update : prio;
  if (ev.end_stream) {
    if (s->has_content_length && s->content_length != 0)
      return stream_fail(id, error_code::protocol_error); // 8.1.1
    end_remote(*s);
  }
  ev.fields = st_.fields.first(count);
  progress();
  return ev;
}

event connection::response_headers(stream_slot& s, const hpack::decoded& d) noexcept {
  const std::uint32_t id = s.id;
  if (block_self_dependent_)
    return stream_fail(id, error_code::protocol_error);
  event ev;
  ev.kind = event_kind::headers;
  ev.stream = id;
  ev.end_stream = block_end_stream_;
  if (d.overflow) {
    ++stats_->too_large_lists;
    ev.too_large = true;
    s.headers_received = true;
    if (ev.end_stream)
      end_remote(s);
    return ev;
  }
  std::span<http::field> f = st_.fields.first(d.count);
  std::size_t pseudo = 0;
  bool has_status = false;
  while (pseudo < f.size() && !f[pseudo].name.empty() && f[pseudo].name[0] == ':') {
    const http::field& x = f[pseudo];
    if (x.name != ":status" || has_status || x.value.size() != 3)
      return stream_fail(id, error_code::protocol_error); // 8.3.2
    for (char c : x.value)
      if (c < '0' || c > '9')
        return stream_fail(id, error_code::protocol_error);
    has_status = true;
    ev.status = static_cast<std::uint16_t>((x.value[0] - '0') * 100 + (x.value[1] - '0') * 10 +
                                           (x.value[2] - '0'));
    ++pseudo;
  }
  for (std::size_t i = pseudo; i < f.size(); ++i)
    if (!f[i].name.empty() && f[i].name[0] == ':')
      return stream_fail(id, error_code::protocol_error);
  // 101 is not used in HTTP/2 (8.6).
  if (!has_status || ev.status < 100 || ev.status == 101)
    return stream_fail(id, error_code::protocol_error);
  if (ev.status < 200) {
    // An interim response: more field sections follow, so it cannot end the stream (8.1).
    if (ev.end_stream)
      return stream_fail(id, error_code::protocol_error);
    stream_slot tmp{};
    if (!check_fields(f, pseudo, tmp, false, nullptr, nullptr))
      return stream_fail(id, error_code::protocol_error);
    ev.interim = true;
  } else {
    if (!check_fields(f, pseudo, s, false, nullptr, nullptr))
      return stream_fail(id, error_code::protocol_error);
    if (ev.status == 304 || ev.status == 204)
      s.head_request = true; // no content follows, whatever Content-Length says
    s.headers_received = true;
  }
  std::size_t count = f.size() - pseudo;
  for (std::size_t i = 0; i < count; ++i)
    st_.fields[i] = st_.fields[pseudo + i];
  ev.fields = st_.fields.first(count);
  if (ev.end_stream && !ev.interim) {
    if (s.has_content_length && s.content_length != 0 && !s.head_request)
      return stream_fail(id, error_code::protocol_error);
    end_remote(s);
  }
  progress();
  return ev;
}

event connection::trailer_headers(stream_slot& s, const hpack::decoded& d) noexcept {
  const std::uint32_t id = s.id;
  // A field section after the first must end the stream (8.1).
  if (!block_end_stream_ || block_self_dependent_)
    return stream_fail(id, error_code::protocol_error);
  event ev;
  ev.kind = event_kind::headers;
  ev.stream = id;
  ev.end_stream = true;
  ev.trailers = true;
  if (d.overflow) {
    ++stats_->too_large_lists;
    ev.too_large = true;
  } else {
    std::span<http::field> f = st_.fields.first(d.count);
    stream_slot tmp{};
    for (const auto& x : f)
      if (!x.name.empty() && x.name[0] == ':')
        return stream_fail(id, error_code::protocol_error); // 8.1: no pseudo fields
    if (!check_fields(f, 0, tmp, cfg_->side == role::server, nullptr, nullptr))
      return stream_fail(id, error_code::protocol_error);
    ev.fields = f;
  }
  if (s.has_content_length && !s.head_request && s.data_received != s.content_length)
    return stream_fail(id, error_code::protocol_error);
  end_remote(s);
  progress();
  return ev;
}

event connection::on_priority(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  if (p.size() != 5)
    return stream_fail(h.stream, error_code::frame_size_error); // 6.3
  if ((read_u32(p.data()) & 0x7fffffff) == h.stream)
    return stream_fail(h.stream, error_code::protocol_error); // 5.3.1
  // RFC 9113's priority signals are ignored (5.3.2; RFC 9218 priorities are used).
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::on_rst_stream(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 4)
    return fail(error_code::frame_size_error);
  if (h.stream == 0 || idle(h.stream))
    return fail(error_code::protocol_error); // 6.4
  ++stats_->resets_received;
  stream_slot* s = slot(h.stream);
  if (!s || s->state == stream_state::idle_prioritized) {
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {};
  }
  if (cfg_->side == role::server && !s->response_done) {
    // Rapid reset (CVE-2023-44487): a budget of streams the peer abandons.
    if (reset_left_ == 0) {
      ++stats_->rapid_resets;
      return fail(error_code::enhance_your_calm);
    }
    --reset_left_;
  }
  s->response_done = false; // a reset earns nothing back
  close(*s);
  event ev;
  ev.kind = event_kind::reset;
  ev.stream = h.stream;
  ev.code = static_cast<error_code>(read_u32(p.data()));
  return ev;
}

event connection::on_settings(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if (h.flags & flags::ack) {
    if (!p.empty())
      return fail(error_code::frame_size_error);
    if (settings_unacked_ == 0) {
      if (!spend_control())
        return fail(error_code::enhance_your_calm);
      return {};
    }
    --settings_unacked_;
    // Ours take effect (6.5.3).
    dec_.set_settings_max(cfg_->header_table_size);
    const std::int64_t delta =
        static_cast<std::int64_t>(cfg_->initial_window_size) - local_initial_window_;
    for (auto& s : st_.streams)
      if (s.id != 0 && s.state != stream_state::idle_prioritized)
        s.recv_window += delta;
    local_initial_window_ = cfg_->initial_window_size;
    return {};
  }
  if (p.size() % 6 != 0)
    return fail(error_code::frame_size_error);
  const bool first = !settings_received_;
  settings_received_ = true;
  for (std::size_t i = 0; i < p.size(); i += 6) {
    const auto id = static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[i]) << 8 |
                                               static_cast<std::uint16_t>(p[i + 1]));
    const std::uint32_t v = read_u32(p.data() + i + 2);
    switch (static_cast<setting_id>(id)) {
    case setting_id::header_table_size:
      enc_.set_peer_max(v);
      break;
    case setting_id::enable_push:
      if (v > 1 || (v == 1 && cfg_->side == role::client))
        return fail(error_code::protocol_error);
      break;
    case setting_id::max_concurrent_streams:
      peer_max_streams_ = v;
      break;
    case setting_id::initial_window_size: {
      if (v > max_window)
        return fail(error_code::flow_control_error);
      const std::int64_t delta = static_cast<std::int64_t>(v) - peer_initial_window_;
      for (auto& s : st_.streams)
        if (s.id != 0 && s.state != stream_state::idle_prioritized) {
          s.send_window += delta;
          if (s.send_window > max_window)
            return fail(error_code::flow_control_error); // 6.9.2
        }
      peer_initial_window_ = v;
      break;
    }
    case setting_id::max_frame_size:
      if (v < min_max_frame_size || v > max_max_frame_size)
        return fail(error_code::protocol_error);
      peer_max_frame_ = v;
      break;
    case setting_id::max_header_list_size:
      break; // advisory (10.5.1)
    case setting_id::no_rfc7540_priorities: {
      // RFC 9218 2.1: 0 or 1, and not changed after the first SETTINGS.
      if (v > 1)
        return fail(error_code::protocol_error);
      const bool on = v == 1;
      if (!first && on != peer_no_rfc7540_)
        return fail(error_code::protocol_error);
      peer_no_rfc7540_ = on;
      break;
    }
    default:
      break; // unknown settings are ignored (6.5.2)
    }
  }
  peer_no_rfc7540_known_ = true;
  if (!first && !spend_control())
    return fail(error_code::enhance_your_calm);
  if (settings_acks_owed_ >= cfg_->max_pending_settings_acks) {
    ++stats_->settings_floods;
    return fail(error_code::enhance_your_calm);
  }
  ++settings_acks_owed_;
  return {};
}

event connection::on_ping(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 8)
    return fail(error_code::frame_size_error);
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  if (h.flags & flags::ack)
    return {};
  if (pings_owed_ >=
      std::min(cfg_->max_pending_pings, static_cast<std::uint32_t>(pings_.size()))) {
    ++stats_->ping_floods;
    return fail(error_code::enhance_your_calm);
  }
  std::memcpy(pings_[pings_owed_++].data(), p.data(), 8);
  return {};
}

event connection::on_goaway(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if (p.size() < 8)
    return fail(error_code::frame_size_error);
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  const std::uint32_t last = read_u32(p.data()) & 0x7fffffff;
  peer_goaway_ = true;
  peer_goaway_last_ = std::min(peer_goaway_last_, last);
  // Our streams above it were not processed: they end here (the caller may retry them).
  for (auto& s : st_.streams)
    if (s.id != 0 && !peer_initiated(s.id) && s.id > peer_goaway_last_)
      s = {};
  event ev;
  ev.kind = event_kind::goaway;
  ev.last_stream = peer_goaway_last_;
  ev.code = static_cast<error_code>(read_u32(p.data() + 4));
  return ev;
}

event connection::on_window_update(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 4)
    return fail(error_code::frame_size_error);
  const std::uint32_t inc = read_u32(p.data()) & 0x7fffffff;
  if (h.stream == 0) {
    if (inc == 0)
      return fail(error_code::protocol_error); // 6.9
    conn_send_ += inc;
    if (conn_send_ > max_window)
      return fail(error_code::flow_control_error); // 6.9.1
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {};
  }
  if (idle(h.stream))
    return fail(error_code::protocol_error);
  stream_slot* s = slot(h.stream);
  if (!s || s->state == stream_state::idle_prioritized) {
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {}; // closed: it may have been in flight (5.1)
  }
  if (inc == 0)
    return stream_fail(h.stream, error_code::protocol_error);
  s->send_window += inc;
  if (s->send_window > max_window)
    return stream_fail(h.stream, error_code::flow_control_error);
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::on_priority_update(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (cfg_->side == role::client || h.stream != 0)
    return fail(error_code::protocol_error); // RFC 9218 7.1
  if (p.size() < 4)
    return fail(error_code::frame_size_error);
  const std::uint32_t id = read_u32(p.data()) & 0x7fffffff;
  if (id == 0 || !peer_initiated(id))
    return fail(error_code::protocol_error); // 0, or a push stream (never promised)
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  const std::string_view v(reinterpret_cast<const char*>(p.data() + 4), p.size() - 4);
  if (stream_slot* s = slot(id)) {
    s->prio = parse_priority(v);
    return {};
  }
  if (!idle(id))
    return {}; // closed: nothing left to schedule
  // Buffered for an idle stream, counted against the stream limit (RFC 9218 7.1).
  stream_slot* s = new_slot(id);
  if (!s)
    return fail(error_code::protocol_error);
  s->state = stream_state::idle_prioritized;
  s->prio = parse_priority(v);
  return {};
}

// --- output -----------------------------------------------------------------------------

bool connection::wants_control() const noexcept {
  return settings_owed_ || conn_window_owed_ || settings_acks_owed_ || pings_owed_ ||
         resets_owed_ || goaway_owed_ || windows_owed_ ||
         (!failed_ && conn_unacked_ >= std::max<std::uint32_t>(1, cfg_->connection_window / 2));
}

std::size_t connection::write_control(std::span<std::byte> out) noexcept {
  std::size_t n = 0;
  const auto room = [&](std::size_t k) { return out.size() - n >= k; };
  if (settings_owed_) {
    // A client's preface is the magic, then its SETTINGS (3.4).
    const std::size_t magic = cfg_->side == role::client ? client_preface.size() : 0;
    setting s[8];
    std::size_t k = 0;
    if (cfg_->header_table_size != 4096)
      s[k++] = {setting_id::header_table_size, cfg_->header_table_size};
    if (cfg_->side == role::client)
      s[k++] = {setting_id::enable_push, 0};
    s[k++] = {setting_id::max_concurrent_streams, static_cast<std::uint32_t>(st_.streams.size())};
    if (cfg_->initial_window_size != default_window)
      s[k++] = {setting_id::initial_window_size, cfg_->initial_window_size};
    if (cfg_->max_frame_size != min_max_frame_size)
      s[k++] = {setting_id::max_frame_size, cfg_->max_frame_size};
    s[k++] = {setting_id::max_header_list_size, cfg_->max_header_list_size};
    s[k++] = {setting_id::no_rfc7540_priorities, 1};
    if (!room(magic + frame_header_size + 6 * k))
      return n;
    for (std::size_t i = 0; i < magic; ++i)
      out[n + i] = static_cast<std::byte>(client_preface[i]);
    n += magic;
    n += write_settings(out.data() + n, {s, k});
    settings_owed_ = false;
    ++settings_unacked_;
  }
  if (conn_window_owed_) {
    if (!room(13))
      return n;
    n += write_window_update(out.data() + n, 0, cfg_->connection_window - default_window);
    conn_window_owed_ = false;
  }
  for (; settings_acks_owed_; --settings_acks_owed_) {
    if (!room(9))
      return n;
    n += write_settings_ack(out.data() + n);
  }
  while (pings_owed_) {
    if (!room(17))
      return n;
    std::byte opaque[8];
    std::memcpy(opaque, pings_[0].data(), 8);
    n += write_ping(out.data() + n, opaque, true);
    for (std::uint32_t i = 1; i < pings_owed_; ++i)
      pings_[i - 1] = pings_[i];
    --pings_owed_;
  }
  while (resets_owed_) {
    if (!room(13))
      return n;
    n += write_rst_stream(out.data() + n, resets_[0].first, resets_[0].second);
    for (std::uint32_t i = 1; i < resets_owed_; ++i)
      resets_[i - 1] = resets_[i];
    --resets_owed_;
  }
  if (!failed_) {
    if (conn_unacked_ >= std::max<std::uint32_t>(1, cfg_->connection_window / 2)) {
      if (!room(13))
        return n;
      n += write_window_update(out.data() + n, 0, conn_unacked_);
      conn_recv_ += conn_unacked_;
      conn_unacked_ = 0;
    }
    if (windows_owed_) {
      const std::uint32_t half = std::max<std::uint32_t>(1, local_initial_window_ / 2);
      for (auto& s : st_.streams) {
        if (s.id == 0 || s.recv_unacked < half ||
            (s.state != stream_state::open && s.state != stream_state::half_closed_local))
          continue;
        if (!room(13))
          return n;
        n += write_window_update(out.data() + n, s.id, s.recv_unacked);
        s.recv_window += s.recv_unacked;
        s.recv_unacked = 0;
      }
      windows_owed_ = false;
    }
  }
  if (goaway_owed_) {
    if (!room(17))
      return n;
    n += write_goaway(out.data() + n, goaway_last_, goaway_code_);
    goaway_owed_ = false;
  }
  return n;
}

std::size_t connection::headers_bound(const header_list& h) const noexcept {
  std::size_t blk = hpack::encoder::max_begin_size + h.prepared.size();
  for (const auto& f : h.pseudo)
    blk += hpack::encoder::max_field_size(f.name, f.value);
  for (const auto& f : h.fields)
    blk += hpack::encoder::max_field_size(f.name, f.value);
  return blk + frame_header_size * (blk / peer_max_frame_ + 1);
}

std::expected<std::size_t, send_error> connection::encode_block(std::uint32_t stream,
                                                                const header_list& h,
                                                                bool end_stream,
                                                                std::span<std::byte> out) noexcept {
  if (out.size() < headers_bound(h))
    return std::unexpected(send_error::no_room);
  for (const auto& f : h.pseudo) {
    if (f.name.size() < 2 || f.name[0] != ':' || !valid_name(f.name.substr(1)) ||
        !valid_value(f.value))
      return std::unexpected(send_error::invalid_field);
  }
  for (const auto& f : h.fields) {
    // Names are lowercased by the encoder (8.2.1); what we send is checked as what we
    // receive: valid values (8.2.1), no connection-specific fields, TE only "trailers"
    // (8.2.2).
    if (f.name.empty() || !token(f.name) || !valid_value(f.value))
      return std::unexpected(send_error::invalid_field);
    char lower_name[24] = {};
    if (f.name.size() < sizeof lower_name) {
      for (std::size_t i = 0; i < f.name.size(); ++i)
        lower_name[i] = hpack::lower(f.name[i]);
      const std::string_view n(lower_name, f.name.size());
      if (connection_specific(n) || (n == "te" && f.value != "trailers"))
        return std::unexpected(send_error::invalid_field);
    }
  }
  std::byte* blk = out.data() + frame_header_size;
  std::size_t len = enc_.begin_block(blk);
  for (const auto& f : h.pseudo)
    len += enc_.encode(blk + len, f.name, f.value, hpack::indexing::without);
  if (!h.prepared.empty()) {
    std::memcpy(blk + len, h.prepared.data(), h.prepared.size());
    len += h.prepared.size();
  }
  for (const auto& f : h.fields)
    len += enc_.encode(blk + len, f.name, f.value, hpack::indexing::incremental);
  // HEADERS then CONTINUATION frames of at most the peer's frame size (4.3, 6.10): the
  // fragments after the first move up to make room for their frame headers.
  const std::size_t mf = peer_max_frame_;
  const std::size_t frames = len == 0 ? 1 : (len + mf - 1) / mf;
  for (std::size_t k = frames - 1; k >= 1; --k) {
    const std::size_t src = frame_header_size + k * mf;
    const std::size_t sz = std::min(mf, len - k * mf);
    const std::size_t dst = src + frame_header_size * k;
    std::memmove(out.data() + dst, out.data() + src, sz);
    write_frame_header(out.data() + dst - frame_header_size,
                       {static_cast<std::uint32_t>(sz), frame_type::continuation,
                        k + 1 == frames ? flags::end_headers : std::uint8_t{0}, stream});
  }
  std::uint8_t fl = end_stream ? flags::end_stream : 0;
  if (frames == 1)
    fl |= flags::end_headers;
  write_frame_header(out.data(), {static_cast<std::uint32_t>(std::min(mf, len)),
                                  frame_type::headers, fl, stream});
  return len + frame_header_size * frames;
}

std::expected<std::size_t, send_error> connection::write_headers(std::uint32_t stream,
                                                                 const header_list& h,
                                                                 bool end_stream,
                                                                 std::span<std::byte> out) noexcept {
  if (failed_)
    return std::unexpected(send_error::failed);
  stream_slot* s = slot(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_remote))
    return std::unexpected(send_error::not_writable);
  auto n = encode_block(stream, h, end_stream, out);
  if (n && end_stream)
    end_local(*s);
  return n;
}

std::expected<std::size_t, send_error> connection::write_request(const header_list& h,
                                                                 bool end_stream,
                                                                 std::span<std::byte> out,
                                                                 std::uint32_t& stream) noexcept {
  if (failed_)
    return std::unexpected(send_error::failed);
  if (cfg_->side != role::client)
    return std::unexpected(send_error::not_writable);
  if (peer_goaway_ || next_local_stream_ > max_stream_id ||
      active_streams() >= peer_max_streams_)
    return std::unexpected(send_error::refused);
  if (out.size() < headers_bound(h))
    return std::unexpected(send_error::no_room);
  stream_slot* s = new_slot(next_local_stream_);
  if (!s)
    return std::unexpected(send_error::refused);
  s->state = stream_state::open;
  s->send_window = peer_initial_window_;
  s->recv_window = local_initial_window_;
  for (const auto& f : h.pseudo)
    if (f.name == ":method" && f.value == "HEAD")
      s->head_request = true;
  auto n = encode_block(s->id, h, end_stream, out);
  if (!n) {
    *s = {};
    return n;
  }
  stream = s->id;
  next_local_stream_ += 2;
  ++stats_->streams_opened;
  if (end_stream)
    end_local(*s);
  return n;
}

data_written connection::write_data(std::uint32_t stream, std::span<const std::byte> data,
                                    bool end_stream, std::span<std::byte> out) noexcept {
  data_written r;
  if (failed_)
    return r;
  stream_slot* s = slot(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_remote))
    return r;
  const std::uint8_t urgency = s->prio.urgency;
  const bool incremental = s->prio.incremental;
  for (;;) {
    if (out.size() - r.written < frame_header_size)
      break;
    const std::int64_t window = std::min(conn_send_, s->send_window);
    std::size_t n = data.size() - r.taken;
    n = std::min<std::size_t>(n, static_cast<std::size_t>(std::max<std::int64_t>(window, 0)));
    n = std::min<std::size_t>(n, peer_max_frame_);
    n = std::min(n, out.size() - r.written - frame_header_size);
    const bool last = r.taken + n == data.size();
    if (n == 0 && !(end_stream && last))
      break;
    const std::uint8_t fl = end_stream && last ? flags::end_stream : 0;
    std::byte* p = out.data() + r.written;
    write_frame_header(p, {static_cast<std::uint32_t>(n), frame_type::data, fl, stream});
    if (n)
      std::memcpy(p + frame_header_size, data.data() + r.taken, n);
    conn_send_ -= static_cast<std::int64_t>(n);
    s->send_window -= static_cast<std::int64_t>(n);
    r.taken += n;
    r.written += frame_header_size + n;
    if (fl) {
      r.ended = true;
      break;
    }
  }
  if (r.written == 0)
    return r;
  if (r.taken)
    progress();
  // The other kind is preferred next at this urgency (RFC 9218 starvation).
  if (incremental)
    prefer_incremental_ = static_cast<std::uint8_t>(prefer_incremental_ & ~(1u << urgency));
  else
    prefer_incremental_ = static_cast<std::uint8_t>(prefer_incremental_ | (1u << urgency));
  s->served = ++served_counter_;
  s->pending = s->pending > r.taken ? s->pending - r.taken : 0;
  if (r.ended)
    end_local(*s);
  return r;
}

void connection::reset(std::uint32_t stream, error_code code) noexcept {
  if (failed_)
    return;
  if (stream_slot* s = slot(stream)) {
    if (code == error_code::no_error && s->state == stream_state::half_closed_local)
      s->response_done = true;
    close(*s);
  }
  remember_reset(stream);
  if (!queue_reset(stream, code)) {
    ++stats_->reset_floods;
    (void)fail(error_code::enhance_your_calm);
  }
}

void connection::shutdown(error_code code) noexcept {
  if (code != error_code::no_error) {
    (void)fail(code);
    return;
  }
  if (goaway_sent_ || failed_)
    return;
  goaway_sent_ = true;
  goaway_owed_ = true;
  goaway_code_ = error_code::no_error;
  goaway_last_ = last_peer_stream_;
}

void connection::set_pending(std::uint32_t stream, std::uint64_t bytes, bool end) noexcept {
  if (stream_slot* s = slot(stream)) {
    s->pending = bytes;
    s->want_end = end;
  }
}

std::uint32_t connection::next_stream() const noexcept {
  const stream_slot* best_ni[8] = {};
  const stream_slot* best_inc[8] = {};
  int top = 8;
  for (const auto& s : st_.streams) {
    if (s.id == 0 || (s.state != stream_state::open && s.state != stream_state::half_closed_remote))
      continue;
    const bool can = (s.pending > 0 && s.send_window > 0 && conn_send_ > 0) ||
                     (s.pending == 0 && s.want_end);
    if (!can)
      continue;
    const int u = s.prio.urgency;
    if (u < top)
      top = u;
    if (s.prio.incremental) {
      if (!best_inc[u] || s.served < best_inc[u]->served ||
          (s.served == best_inc[u]->served && s.id < best_inc[u]->id))
        best_inc[u] = &s;
    } else if (!best_ni[u] || s.id < best_ni[u]->id) {
      best_ni[u] = &s;
    }
  }
  if (top == 8)
    return 0;
  if (best_ni[top] && best_inc[top])
    return ((prefer_incremental_ >> top) & 1) ? best_inc[top]->id : best_ni[top]->id;
  return best_ni[top] ? best_ni[top]->id : best_inc[top]->id;
}

} // namespace vtr::http2
