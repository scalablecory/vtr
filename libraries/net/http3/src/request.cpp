// server_connection (connection.hpp): request streams. Their frames (RFC 9114 4.1, 7),
// the field section through QPACK (blocked sections included), the request head and its
// checks (4.2, 4.3.1), and the body.
#include <algorithm>
#include <cstring>
#include <vtr/http3/detail/fields.hpp>
#include <vtr/http3/detail/stream_record.hpp>

namespace vtr::http3 {

namespace {

constexpr std::size_t read_chunk = 2048;

// A heap block for one decode: the literals' octets, the lines, and the fields built from
// them. Given back by its destructor.
class decode_scratch {
public:
  decode_scratch(alloc::arena_memory& memory, std::size_t bytes, std::size_t lines) noexcept
      : memory_(&memory), bytes_(bytes), lines_(lines) {
    size_ = bytes + lines * (sizeof(qpack::field_line) + sizeof(http::field));
    block_ = memory.take(memory.ctx, size_, alignof(std::max_align_t));
  }
  decode_scratch(const decode_scratch&) = delete;
  decode_scratch& operator=(const decode_scratch&) = delete;
  ~decode_scratch() {
    if (block_ != nullptr)
      memory_->give(memory_->ctx, block_, size_, alignof(std::max_align_t));
  }
  [[nodiscard]] bool ok() const noexcept { return block_ != nullptr; }
  [[nodiscard]] std::span<qpack::field_line> lines() const noexcept {
    return {static_cast<qpack::field_line*>(block_), lines_};
  }
  [[nodiscard]] std::span<http::field> fields() const noexcept {
    return {reinterpret_cast<http::field*>(lines().data() + lines_), lines_};
  }
  [[nodiscard]] std::span<char> bytes() const noexcept {
    return {reinterpret_cast<char*>(fields().data() + lines_), bytes_};
  }

private:
  alloc::arena_memory* memory_;
  std::size_t bytes_, lines_, size_ = 0;
  void* block_ = nullptr;
};

bool pseudo(std::string_view name) noexcept { return !name.empty() && name[0] == ':'; }

} // namespace

void server_connection::read_request(stream_record& s) noexcept {
  const quic::stream_id id = s.id;
  // Input kept while the section was blocked goes first.
  if (!s.blocked && !s.held.empty()) {
    detail::byte_queue held(*memory_);
    held.append(s.held.bytes()); // a copy: request_frames may hold again
    s.held.release();
    if (!request_frames(s, held.bytes()))
      return;
  }
  while (!closed_ && !s.blocked) {
    if (s.fin_read) {
      request_end(s);
      return;
    }
    std::byte buf[read_chunk];
    bool fin = false;
    const auto r = quic_->read(id, buf, fin);
    if (!r)
      return;
    if (fin)
      s.fin_read = true;
    if (s.at == stream_record::phase::offered || s.at == stream_record::phase::answered) {
      if (s.fin_read)
        return maybe_retire(s);
      if (*r == 0)
        return;
      continue; // input after a response or an offered request is not read
    }
    if (!request_frames(s, {buf, *r}))
      return;
    if (*r == 0 && !s.fin_read)
      return;
  }
}

// The frames of a request stream (4.1): HEADERS, DATA frames, at most one trailing
// HEADERS. False when the record is gone (a stream error) or the connection failed.
bool server_connection::request_frames(stream_record& s, std::span<const std::byte> in) noexcept {
  while (!in.empty()) {
    if (s.at == stream_record::phase::answered)
      return true;   // answered here: the rest is not read
    if (s.blocked) { // the rest waits for the section
      if (s.held.append(in))
        return true;
      ++stats_.memory_refusals;
      fail(error_code::internal_error);
      return false;
    }
    const frame_piece piece = s.frames.next(in);
    in = in.subspan(piece.used);
    if (piece.what == frame_piece::kind::more)
      break;
    const std::uint64_t type = piece.type;
    if (piece.what == frame_piece::kind::header) {
      const bool known = type == frame_type::data || type == frame_type::headers ||
                         type == frame_type::settings || type == frame_type::goaway ||
                         type == frame_type::max_push_id || type == frame_type::cancel_push ||
                         type == frame_type::push_promise;
      if (reserved_http2_frame(type) ||
          (known && type != frame_type::data && type != frame_type::headers)) {
        fail(error_code::frame_unexpected); // 7.2.4 to 7.2.8: control frames, push
        return false;
      }
      if (!known) {
        ++stats_.skipped_frames; // 9
      } else if (s.at == stream_record::phase::trailers_done ||
                 (s.at == stream_record::phase::headers && type == frame_type::data)) {
        fail(error_code::frame_unexpected); // 4.1: an invalid sequence of frames
        return false;
      } else if (type == frame_type::headers) {
        s.section.release();
        s.section_skipped = piece.length > 4 * cfg_.max_field_section_size;
        if (piece.last && !headers_payload(s, {}, true))
          return false;
      }
      continue;
    }
    if (type == frame_type::headers) {
      if (!headers_payload(s, piece.bytes, piece.last))
        return false;
    } else if (type == frame_type::data) {
      if (!data_payload(s, piece.bytes))
        return false;
    }
  }
  return true;
}

bool server_connection::headers_payload(stream_record& s, std::span<const std::byte> payload,
                                        bool last) noexcept {
  if (!s.section_skipped && !s.section.append(payload)) {
    ++stats_.memory_refusals;
    s.section.release();
    s.section_unread = true;
    return answer_here(s, 503);
  }
  if (!last)
    return true;
  if (s.section_skipped) {
    // Too large to gather (4.2.2): dropped unread, and its references cancelled.
    s.section_unread = true;
    return answer_here(s, 431);
  }
  return decode_section(s);
}

// Decodes the gathered section: blocked (held until the encoder stream catches up), the
// request's head, or its trailers (decoded for QPACK's state and dropped).
bool server_connection::decode_section(stream_record& s) noexcept {
  const std::span<const std::byte> section = s.section.bytes();
  // A line takes at least one octet and its decoded size at least 32; a literal grows at
  // most 8/5 when Huffman decoded (5-bit codes are the shortest).
  const auto lines = static_cast<std::size_t>(
      std::min<std::uint64_t>(section.size(), cfg_.max_field_section_size / 32 + 1));
  decode_scratch scratch(*memory_, section.size() * 2 + 16, lines);
  if (!scratch.ok()) {
    ++stats_.memory_refusals;
    s.section_unread = true;
    s.section.release();
    return answer_here(s, 503);
  }
  const auto decoded =
      decoder_.decode(section, {scratch.bytes(), scratch.lines(), cfg_.max_field_section_size});
  if (!decoded) {
    fail(error_code::qpack_decompression_failed);
    return false;
  }
  if (decoded->blocked) {
    if (!s.blocked) {
      if (blocked_ >= cfg_.qpack_blocked_streams) {
        fail(error_code::qpack_decompression_failed); // RFC 9204 2.1.2
        return false;
      }
      s.blocked = true;
      s.section_unread = true;
      ++blocked_;
      ++stats_.blocked;
    }
    return true;
  }
  if (s.blocked) {
    s.blocked = false;
    --blocked_;
  }
  if (decoded->required_insert_count != 0) {
    std::byte out[qpack::decoder::max_instruction_size];
    write_decoder_stream(
        {out, decoder_.section_acknowledgment(out, s.id, decoded->required_insert_count)});
    if (closed_)
      return false;
  }
  s.section_unread = false;
  const bool trailers = s.at != stream_record::phase::headers;
  s.at = trailers ? stream_record::phase::trailers_done : stream_record::phase::body;
  s.section.release();
  if (trailers)
    return true;
  if (decoded->overflow || decoded->list_size > cfg_.max_field_section_size)
    return answer_here(s, 431); // 4.2.2
  const auto built = build_head(s, scratch.lines().first(decoded->count), scratch.fields());
  if (built == head_result::malformed) {
    stream_error(s, error_code::message_error);
    return false;
  }
  if (built == head_result::no_memory) {
    ++stats_.memory_refusals;
    return answer_here(s, 503);
  }
  return true;
}

void server_connection::retry_blocked() noexcept {
  for (stream_record* s = streams_; s != nullptr && !closed_;) {
    stream_record* next = s->next;
    if (s->blocked && s->kind == stream_record::role::request) {
      const quic::stream_id id = s->id;
      if (!decode_section(*s))
        return; // the connection failed, or a stream error removed it
      if (!s->blocked && find(id) == s)
        read_request(*s);
    }
    s = next;
  }
}

// 4.3.1: the pseudo fields first, each once, the request ones only; then the regular
// fields (4.2), Cookie crumbs joined (4.2.1), copied into the stream's arena.
server_connection::head_result
server_connection::build_head(stream_record& s, std::span<const qpack::field_line> lines,
                              std::span<http::field> fields) noexcept {
  std::string_view method, scheme, authority, path, host;
  bool has_method = false, has_scheme = false, has_authority = false, has_path = false;
  std::size_t at = 0;
  for (; at < lines.size() && pseudo(lines[at].name); ++at) {
    const qpack::field_line& x = lines[at];
    if (!detail::valid_value(x.value))
      return head_result::malformed;
    if (x.name == ":method" && !has_method) {
      has_method = true;
      method = x.value;
    } else if (x.name == ":scheme" && !has_scheme) {
      has_scheme = true;
      scheme = x.value;
    } else if (x.name == ":authority" && !has_authority) {
      has_authority = true;
      authority = x.value;
    } else if (x.name == ":path" && !has_path) {
      has_path = true;
      path = x.value;
    } else {
      return head_result::malformed; // unknown, repeated, :status or :protocol
    }
  }
  if (!has_method || !detail::token(method) || !detail::visible(authority) ||
      !detail::visible(path) || !detail::visible(scheme))
    return head_result::malformed;
  if (method == "CONNECT") {
    if (has_scheme || has_path || authority.empty()) // 4.4
      return head_result::malformed;
  } else if (!has_scheme || !has_path || path.empty()) {
    return head_result::malformed;
  }
  std::size_t count = 0, cookies = 0, cookie_bytes = 0;
  for (std::size_t i = at; i < lines.size(); ++i) {
    const qpack::field_line& x = lines[i];
    if (pseudo(x.name) || !detail::valid_name(x.name) || !detail::valid_value(x.value) ||
        detail::connection_specific(x.name))
      return head_result::malformed;
    if (x.name == "te" && x.value != "trailers")
      return head_result::malformed;
    if (x.name == "content-length") {
      std::uint64_t v = 0;
      if (!detail::parse_length(x.value, v) || (s.has_content_length && v != s.content_length))
        return head_result::malformed;
      s.has_content_length = true;
      s.content_length = v;
    } else if (x.name == "host") {
      if (!host.empty() && host != x.value)
        return head_result::malformed;
      host = x.value;
    }
    if (x.name == "cookie") {
      cookie_bytes += (cookies++ ? 2 : 0) + x.value.size();
      if (cookies > 1)
        continue;
    }
    fields[count++] = {x.name, x.value};
  }
  if (has_authority && !host.empty() && host != authority)
    return head_result::malformed; // 8.3.1 of RFC 9113, as 4.3.1 here: they must agree
  // The joined Cookie, into the arena (the copy below copies the view's bytes again).
  if (cookies > 1) {
    auto* joined = static_cast<char*>(s.arena.allocate(cookie_bytes, 1));
    if (joined == nullptr)
      return head_result::no_memory;
    std::size_t n = 0;
    for (std::size_t i = at; i < lines.size(); ++i)
      if (lines[i].name == "cookie") {
        if (n != 0) {
          joined[n++] = ';';
          joined[n++] = ' ';
        }
        std::memcpy(joined + n, lines[i].value.data(), lines[i].value.size());
        n += lines[i].value.size();
      }
    for (std::size_t i = 0; i < count; ++i)
      if (fields[i].name == "cookie") {
        fields[i].value = {joined, n};
        break;
      }
  }
  // The pseudo fields' values, then the regular fields, into the arena: the views above
  // point into the dynamic table and the scratch.
  http::field pseudo_fields[3] = {{"", method}, {"", has_path ? path : authority}, {"", authority}};
  std::span<const http::field> kept_pseudo, kept;
  if (!http::copy_fields(s.arena, pseudo_fields, kept_pseudo) ||
      !http::copy_fields(s.arena, fields.first(count), kept))
    return head_result::no_memory;
  s.head.clear();
  s.head.method = kept_pseudo[0].value;
  s.head.target = kept_pseudo[1].value;
  s.head.version_major = 3;
  s.head.fields = kept.data();
  s.head.field_count = static_cast<std::uint32_t>(kept.size());
  if (has_authority) {
    s.head.host = kept_pseudo[2].value;
  } else {
    for (const http::field& f : kept)
      if (f.name == "host")
        s.head.host = f.value;
  }
  if (s.has_content_length) {
    s.head.body = http::framing::length;
    s.head.content_length = s.content_length;
  }
  s.head_request = method == "HEAD";
  return head_result::ok;
}

// A DATA payload into the request's body, past max_body a 413 at once.
bool server_connection::data_payload(stream_record& s,
                                     std::span<const std::byte> payload) noexcept {
  s.data_received += payload.size();
  if (s.has_content_length && s.data_received > s.content_length) {
    stream_error(s, error_code::message_error); // 4.1.2
    return false;
  }
  if (payload.empty())
    return true;
  if (s.body_size + payload.size() > cfg_.max_body)
    return answer_here(s, 413);
  if (s.body_capacity - s.body_size < payload.size()) {
    std::size_t want = std::max<std::size_t>(s.body_capacity * 2, 256);
    while (want - s.body_size < payload.size())
      want *= 2;
    want = static_cast<std::size_t>(std::min<std::uint64_t>(want, cfg_.max_body));
    auto* grown = static_cast<std::byte*>(s.arena.allocate(want, 1));
    if (grown == nullptr) {
      ++stats_.memory_refusals;
      return answer_here(s, 503);
    }
    if (s.body_size != 0)
      std::memcpy(grown, s.body, s.body_size);
    s.body = grown;
    s.body_capacity = want;
  }
  std::memcpy(s.body + s.body_size, payload.data(), payload.size());
  s.body_size += payload.size();
  return true;
}

// The stream's end has been read.
void server_connection::request_end(stream_record& s) noexcept {
  if (s.frames.in_payload() || s.frames.held() != 0) {
    fail(error_code::frame_error); // 7.1: the last frame was cut by the end
    return;
  }
  if (s.at == stream_record::phase::headers) {
    stream_error(s, error_code::request_incomplete); // 4.1: no HEADERS
    return;
  }
  if (s.has_content_length && s.data_received != s.content_length) {
    stream_error(s, error_code::message_error); // 4.1.2
    return;
  }
  offer(s);
}

void server_connection::offer(stream_record& s) noexcept {
  s.at = stream_record::phase::offered;
  list_ready(s);
}

// Puts `s` at the back of the list poll() reads.
void server_connection::list_ready(stream_record& s) noexcept {
  s.ready = nullptr;
  if (ready_tail_ != nullptr)
    ready_tail_->ready = &s;
  else
    ready_head_ = &s;
  ready_tail_ = &s;
}

} // namespace vtr::http3
