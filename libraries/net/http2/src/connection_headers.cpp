// The HTTP/2 connection's field blocks (RFC 9113 4.3, 6.2, 6.10, 8): HEADERS and
// CONTINUATION frames, decoding, and the checks of request, response and trailer field
// sections. See connection.hpp.
#include <algorithm>
#include <cstring>
#include <vtr/charconv/integer.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/detail/fields.hpp>

namespace vtr::http2 {

using namespace detail;

namespace {

// Visible ASCII only (the :path, :authority and :scheme of a request).
bool visible(std::string_view v) noexcept {
  for (char c : v)
    if (c <= 0x20 || c >= 0x7f)
      return false;
  return true;
}

// A Content-Length value: digits only, at most 19 of them, leading zeros included (every
// such text fits 64 bits, and a longer one is refused rather than read).
bool parse_length(std::string_view v, std::uint64_t& out) noexcept {
  if (v.size() > 19)
    return false;
  const auto value = charconv::to_integer<std::uint64_t>(v);
  if (value.has_value())
    out = *value;
  return value.has_value();
}

// Checks the regular fields from `from`, and reads Content-Length (repeats must agree).
// With `host`, each Host must name the entity `*host` names (the :authority, else the first
// Host), compared after RFC 3986 6.2's normalization under `scheme` (8.3.1). Returns false
// for a malformed list.
bool check_fields(std::span<http::field> f, std::size_t from, stream_slot& s, bool request,
                  std::string_view* host, priority* prio, std::string_view scheme = {}) noexcept {
  for (std::size_t i = from; i < f.size(); ++i) {
    const http::field& x = f[i];
    if (!valid_name(x.name) || !valid_value(x.value) || connection_specific(x.name))
      return false;
    if (request && x.name == "te" && !equal_any_case(x.value, "trailers")) // a token: any case
      return false;
    if (x.name == "content-length") {
      std::uint64_t v = 0;
      if (!parse_length(x.value, v) || (s.has_content_length && v != s.content_length))
        return false;
      s.has_content_length = true;
      s.content_length = v;
    } else if (host && x.name == "host") {
      if (!host->empty() && !http::detail::same_authority(*host, x.value, scheme))
        return false;
      if (host->empty())
        *host = x.value;
    } else if (prio && x.name == "priority") {
      *prio = parse_priority(x.value);
    }
  }
  return true;
}

} // namespace

event connection::on_headers(const frame_header& h, std::span<const std::byte> p) noexcept {
  std::size_t prefix = 0, pad = 0;
  if (event e = start_headers(h, p, prefix, pad); e.kind != event_kind::none)
    return e;
  append_block(p.subspan(prefix, h.length - prefix - pad));
  if (h.flags & flags::end_headers)
    return on_block();
  return {};
}

// `p` holds at least the payload's prefix (the pad length and the priority fields), if not
// the whole payload: the fragment's size comes from h.length.
event connection::start_headers(const frame_header& h, std::span<const std::byte> p,
                                std::size_t& prefix, std::size_t& pad) noexcept {
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  prefix = 0;
  pad = 0;
  if (h.flags & flags::padded) {
    if (h.length == 0)
      return fail(error_code::frame_size_error);
    pad = static_cast<std::uint8_t>(p[0]);
    prefix = 1;
  }
  bool self_dependent = false;
  if (h.flags & flags::priority) {
    if (h.length < prefix + 5)
      return fail(error_code::frame_size_error);
    self_dependent = (read_u32(p.data() + prefix) & 0x7fffffff) == h.stream; // 5.3.1
    prefix += 5;
  }
  if (pad > h.length - prefix)
    return fail(error_code::protocol_error); // 6.2
  if (h.length - prefix - pad > st_.block.size()) {
    ++stats_->oversized_blocks;
    return fail(error_code::compression_error);
  }
  in_block_ = true;
  block_stream_ = h.stream;
  continuations_ = 0;
  block_end_stream_ = (h.flags & flags::end_stream) != 0;
  block_self_dependent_ = self_dependent;
  block_size_ = 0;
  return {};
}

event connection::start_continuation(const frame_header& h) noexcept {
  if (!in_block_ || h.stream != block_stream_)
    return fail(error_code::protocol_error); // 6.10
  if (++continuations_ > cfg_->max_continuations) {
    ++stats_->continuation_floods;
    return fail(error_code::enhance_your_calm);
  }
  if (h.length > st_.block.size() - block_size_) {
    ++stats_->oversized_blocks;
    return fail(error_code::compression_error);
  }
  return {};
}

// After start_headers or start_continuation, which checked that the frame's fragment fits.
void connection::append_block(std::span<const std::byte> fragment) noexcept {
  if (!fragment.empty())
    std::memcpy(st_.block.data() + block_size_, fragment.data(), fragment.size());
  block_size_ += static_cast<std::uint32_t>(fragment.size());
}

event connection::on_continuation(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (event e = start_continuation(h); e.kind != event_kind::none)
    return e;
  append_block(p);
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
  if (!d) {
    // A table that could not grow is no longer the peer's: out of memory, the connection
    // cannot keep its compression context (RFC 9113 7, COMPRESSION_ERROR; decision 0124).
    if (d.error() == hpack::error::no_memory)
      ++stats_->table_refusals;
    return fail(error_code::compression_error); // 4.3
  }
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
    if (only_prioritized_ != 0)
      for (auto& x : places())
        if (x.id != 0 && x.id < id && x.state == stream_state::idle_prioritized)
          empty(x);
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
  if (buffered)
    --only_prioritized_;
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
    for (const http::field& x : st_.fields.first(d.count)) // those before the limit
      if (x.name == ":method")
        ev.method = x.value;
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
  } else if (ev.path == "*" ? ev.method != "OPTIONS" // 8.3.1: "*" is OPTIONS's alone
                            : (ev.scheme == "http" || ev.scheme == "https") && ev.path[0] != '/') {
    return stream_fail(id, error_code::protocol_error); // 8.3.1: else path-absolute for these
  }
  // 8.3.1: :scheme and :authority as RFC 3986 writes them (3.1, 3.2); no userinfo in
  // :authority for http and https (nor in CONNECT's host and port).
  if ((has_scheme && !scheme_syntax(ev.scheme)) || !authority_syntax(ev.authority))
    return stream_fail(id, error_code::protocol_error);
  if (ev.authority.find('@') != std::string_view::npos &&
      (ev.method == "CONNECT" || ev.scheme == "http" || ev.scheme == "https"))
    return stream_fail(id, error_code::protocol_error);
  std::string_view host = ev.authority;
  priority prio{};
  if (!check_fields(f, pseudo, *s, true, &host, &prio, ev.scheme))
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
    // Exactly three digits, checked above: read in place.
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

} // namespace vtr::http2
