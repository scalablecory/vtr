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
  // A pulled body is read by read_body only, until its request is released answered or is gone.
  if (s.pulled && !s.gone && (s.claimed || s.at != stream_record::phase::answered)) {
    if (s.claimed)
      note_body(s);
    return;
  }
  // Input kept while the section was blocked goes first.
  if (!s.blocked && !s.held.empty()) {
    detail::byte_queue held(*memory_);
    if (!held.append(s.held.bytes())) { // a copy: request_frames may hold again
      ++stats_.memory_refusals;
      stream_error(s, error_code::request_rejected); // as hold()
      return;
    }
    s.held.release();
    if (!request_frames(s, held.bytes()) ||
        (s.pulled && s.at != stream_record::phase::answered)) // answered: all of it is dropped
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
    if (s.pulled || (*r == 0 && !s.fin_read))
      return; // pulled: offered at its head, the rest held for read_body
  }
}

// Keeps input of `s` for later. Without memory for it the request alone ends, which nobody has
// seen yet (H3_REQUEST_REJECTED: the client may send it again): false, the record gone.
bool server_connection::hold(stream_record& s, std::span<const std::byte> in) noexcept {
  if (s.held.append(in))
    return true;
  ++stats_.memory_refusals;
  stream_error(s, error_code::request_rejected);
  return false;
}

// The frames of a request stream (4.1): HEADERS, DATA frames, at most one trailing
// HEADERS. False when the record is gone (a stream error) or the connection failed.
bool server_connection::request_frames(stream_record& s, std::span<const std::byte> in) noexcept {
  while (!in.empty()) {
    if (s.at == stream_record::phase::answered && s.pull_out == nullptr)
      return true; // answered here: the rest is not read
    if (s.pulled && s.pull_out == nullptr) {
      // Offered at its head: the rest is read_body's (credit not yet extended past it).
      return hold(s, in);
    }
    if (s.blocked && s.pulled) { // read_body keeps what the trailers' section left
      s.pull_left = in.size();
      return true;
    }
    if (s.blocked) // the rest waits for the section
      return hold(s, in);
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
      } else if (s.input_phase() == stream_record::phase::trailers_done ||
                 (s.input_phase() == stream_record::phase::headers && type == frame_type::data)) {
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
// request's head, or its trailers (keep_trailers).
bool server_connection::decode_section(stream_record& s) noexcept {
  const std::span<const std::byte> section = s.section.bytes();
  // Blocked (RFC 9204 2.1.2) while the decoder's table lacks the section's inserts: known
  // from the prefix, before any scratch is taken, and retried only once they arrived.
  const auto required = decoder_.required_insert_count(section);
  if (!required) {
    fail(error_code::qpack_decompression_failed);
    return false;
  }
  if (*required > decoder_.insert_count()) {
    if (!s.blocked) {
      if (blocked_ >= cfg_.qpack_blocked_streams) {
        fail(error_code::qpack_decompression_failed); // RFC 9204 2.1.2
        return false;
      }
      s.blocked = true;
      s.section_unread = true;
      waiting_.push_back(s);
      ++blocked_;
      ++stats_.blocked;
    }
    s.required_inserts = *required;
    return true;
  }
  unblock(s);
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
  VTR_ASSERT(!decoded->blocked); // its inserts are in the table (above)
  if (decoded->required_insert_count != 0) {
    std::byte out[qpack::decoder::max_instruction_size];
    write_decoder_stream(
        {out, decoder_.section_acknowledgment(out, s.id, decoded->required_insert_count)});
    if (closed_)
      return false;
  }
  s.section_unread = false;
  const bool trailers = s.pulled || s.at != stream_record::phase::headers;
  if (s.pulled)
    s.trailers_read = true; // `at` is the response's
  else
    s.at = trailers ? stream_record::phase::trailers_done : stream_record::phase::body;
  s.section.release();
  if (decoded->overflow || decoded->list_size > cfg_.max_field_section_size)
    return answer_here(s, 431); // 4.2.2 (a claimed request's trailers: H3_EXCESSIVE_LOAD)
  if (trailers)
    return keep_trailers(s, scratch.lines().first(decoded->count), scratch.fields());
  const auto built = build_head(s, scratch.lines().first(decoded->count), scratch.fields());
  if (built == head_result::malformed) {
    stream_error(s, error_code::message_error);
    return false;
  }
  if (built == head_result::no_memory) {
    ++stats_.memory_refusals;
    return answer_here(s, 503);
  }
  arrives(s);
  // RFC 9110 10.1.1: a 100-continue expectation with content to come is answered by an
  // immediate 100 (Continue) on the stream, ahead of the final response (RFC 9114 4.1).
  if (s.head.expect_continue && !s.fin_read) {
    if (!encode_head(s, 100, {}, unknown_length, 0)) {
      stream_error(s, error_code::internal_error);
      return false;
    }
    flush_out(s);
  }
  if (cfg_.offer_heads) { // offered now, its body pulled (the input after it held)
    s.pulled = true;
    list_ready(s);
  }
  return true;
}

void server_connection::retry_blocked() noexcept {
  waiting_.for_each([this](stream_record& s) { // config::qpack_blocked_streams at most
    if (closed_ || decoder_.insert_count() < s.required_inserts)
      return;
    // Its inserts are in: decoded now. False: the connection failed, or the record went (a stream
    // error, an answer here); the other records are retried.
    const quic::stream_id id = s.id;
    if (decode_section(s) && find(id) == &s)
      read_request(s);
    else if (!closed_ && find(id) == &s && s.claimed)
      note_body(s); // its trailers could not be read: who reads the body, or writes, hears of it
  });
}

void server_connection::unblock(stream_record& s) noexcept {
  if (!s.blocked)
    return;
  s.blocked = false;
  --blocked_;
  intrusive_list<stream_record, detail::waiting_hook>::erase(s);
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
  if (!has_method || !detail::token(method) || !detail::visible(path))
    return head_result::malformed;
  if (method == "CONNECT") {
    if (has_scheme || has_path || authority.empty()) // 4.4
      return head_result::malformed;
  } else if (!has_scheme || !has_path || path.empty()) {
    return head_result::malformed;
  }
  // 4.3.1: :scheme and :authority as RFC 3986 writes them; for http and https no userinfo
  // and a :path that is path-absolute, or "*" (RFC 9110 7.1: OPTIONS alone).
  const bool web = scheme == "http" || scheme == "https";
  if ((has_scheme && !detail::scheme_syntax(scheme)) || !detail::authority_syntax(authority) ||
      (web && authority.find('@') != std::string_view::npos) ||
      (path == "*" && method != "OPTIONS") || (web && path != "*" && path.front() != '/'))
    return head_result::malformed;
  std::size_t count = 0, cookies = 0, cookie_bytes = 0;
  bool has_host = false;
  for (std::size_t i = at; i < lines.size(); ++i) {
    const qpack::field_line& x = lines[i];
    if (pseudo(x.name) || !detail::valid_name(x.name) || !detail::valid_value(x.value) ||
        detail::connection_specific(x.name))
      return head_result::malformed;
    if (x.name == "te" && !detail::equal_any_case(x.value, "trailers")) // a token: any case
      return head_result::malformed;
    if (x.name == "content-length") {
      std::uint64_t v = 0;
      if (!detail::parse_length(x.value, v) || (s.has_content_length && v != s.content_length))
        return head_result::malformed;
      s.has_content_length = true;
      s.content_length = v;
    } else if (x.name == "host") {
      if (has_host && !http::detail::same_authority(host, x.value, scheme))
        return head_result::malformed;
      has_host = true;
      host = x.value;
    }
    if (x.name == "cookie") {
      cookie_bytes += (cookies++ ? 2 : 0) + x.value.size();
      if (cookies > 1)
        continue;
    }
    fields[count++] = {x.name, x.value};
  }
  // 8.3.1 of RFC 9113, as 4.3.1 here: they name one entity, after RFC 3986 6.2.
  if (has_authority && has_host && !http::detail::same_authority(host, authority, scheme))
    return head_result::malformed;
  // 4.3.1: a scheme whose authority is mandatory (http, https) names it by :authority or
  // Host, and whichever is present is not empty.
  if (web && ((!has_authority && !has_host) || (has_authority && authority.empty()) ||
              (has_host && host.empty())))
    return head_result::malformed;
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
  for (const http::field& f : kept) // RFC 9110 10.1.1: the one expectation defined
    if (f.name == "expect")
      s.head.expect_continue = detail::equal_any_case(f.value, "100-continue");
  return head_result::ok;
}

// The trailer section (4.1): regular fields only, checked as a head's are (4.2; a
// pseudo-header field, 4.3, makes it malformed: H3_MESSAGE_ERROR, as valid_name refuses
// its ':'), copied into the stream's arena as the head's trailers
// (http::request_head::trailers).
bool server_connection::keep_trailers(stream_record& s, std::span<const qpack::field_line> lines,
                                      std::span<http::field> fields) noexcept {
  std::size_t count = 0;
  for (const qpack::field_line& x : lines) {
    if (!detail::valid_name(x.name) || !detail::valid_value(x.value) ||
        detail::connection_specific(x.name) ||
        (x.name == "te" && !detail::equal_any_case(x.value, "trailers"))) {
      stream_error(s, error_code::message_error);
      return false;
    }
    fields[count++] = {x.name, x.value};
  }
  std::span<const http::field> kept;
  if (count != 0 && !http::copy_fields(s.arena, fields.first(count), kept)) {
    ++stats_.memory_refusals;
    return answer_here(s, 503);
  }
  s.head.trailer_fields = kept.data();
  s.head.trailer_count = static_cast<std::uint32_t>(kept.size());
  return true;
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
  if (s.pulled) { // into read_body's buffer, which the input came in (at or behind it)
    std::memmove(s.pull_out + s.pull_have, payload.data(), payload.size());
    s.pull_have += payload.size();
    return true;
  }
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
  if (s.pulled)
    s.body_ended = true; // offered already
  else
    offer(s);
}

void server_connection::offer(stream_record& s) noexcept {
  s.at = stream_record::phase::offered;
  list_ready(s);
}

// Puts `s` at the back of the list poll() reads, unless it is on it.
void server_connection::list_ready(stream_record& s) noexcept {
  if (!static_cast<detail::ready_hook&>(s).linked())
    ready_.push_back(s);
}

// --- Pulled bodies (connection.hpp's "Pulled bodies") ----------------------------------

// A claimed pulled request's stream has input: poll says so (event_kind::body) once until
// read_body runs.
void server_connection::note_body(stream_record& s) noexcept {
  if (s.body_ready)
    return;
  s.body_ready = true;
  list_ready(s);
}

bool server_connection::body_pulled(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  return s != nullptr && s->pulled;
}

body_piece server_connection::read_body(quic::stream_id stream, std::span<std::byte> out) noexcept {
  body_piece got;
  stream_record* s = find(stream);
  if (s == nullptr || !s->pulled || !s->claimed || out.empty()) {
    got.failed = true;
    return got;
  }
  s->pull_begun = true;
  s->body_ready = false;
  while (got.size < out.size()) {
    if (s->gone || closed_) {
      got.failed = got.size == 0; // what came before goes first
      return got;
    }
    if (s->body_ended) {
      got.ended = true;
      return got;
    }
    if (s->blocked) // the trailers' section waits on the encoder stream
      return got;
    if (s->held.empty() && s->fin_read) {
      request_end(*s); // the end checked: body_ended, or a stream or connection error
      continue;
    }
    std::size_t taken = 0;
    bool drained = false;
    if (!pull(*s, out.subspan(got.size), taken, drained)) {
      got = {.size = 0, .ended = false, .failed = true};
      return got;
    }
    got.size += taken;
    if (drained)
      return got; // nothing more has arrived
  }
  return got;
}

// One step of read_body: input into `room` (the held input first, else what QUIC has, at
// most room's size, so credit grows by what is read), its frames read in place and the
// payloads moved to room's front (`out_size` of them); `out_drained` when QUIC had less
// than the room and no end. False on a stream error (the record kept, gone) or the
// connection's failure.
bool server_connection::pull(stream_record& s, std::span<std::byte> room, std::size_t& out_size,
                             bool& out_drained) noexcept {
  out_drained = false;
  std::size_t n = 0;
  const bool from_held = !s.held.empty();
  if (from_held) {
    n = std::min(room.size(), s.held.size());
    std::memcpy(room.data(), s.held.bytes().data(), n);
  } else {
    bool fin = false;
    const auto r = quic_->read(s.id, room, fin);
    if (!r)
      return false; // gone from QUIC (its reset is on its way)
    if (fin)
      s.fin_read = true;
    n = *r;
    out_drained = !fin && n < room.size();
  }
  s.pull_out = room.data();
  s.pull_have = 0;
  s.pull_left = 0;
  const bool kept = request_frames(s, {room.data(), n});
  s.pull_out = nullptr;
  if (!kept)
    return false;
  out_size = s.pull_have;
  if (from_held) {
    s.held.consume(n - s.pull_left);
  } else if (s.pull_left != 0 && !s.held.append(room.subspan(n - s.pull_left, s.pull_left))) {
    ++stats_.memory_refusals;
    stream_error(s, error_code::internal_error); // claimed: kept, gone, until release()
    return false;
  }
  return true;
}

void server_connection::gather(quic::stream_id stream) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr || !s->pulled || !s->claimed || s->pull_begun || s->gone || closed_)
    return;
  s->pulled = false;
  s->claimed = false;
  s->regathered = true;
  s->body_ready = false;
  if (s->trailers_read)
    s->at = stream_record::phase::trailers_done;
  arrives(*s);
  read_request(*s);
}

} // namespace vtr::http3
