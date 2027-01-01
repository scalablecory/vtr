// server_connection (connection.hpp): output. Responses encoded by QPACK into a HEADERS
// frame and the body as a DATA frame (RFC 9114 4.1), the answers made here (413, 431,
// 503), stream errors, and the queues that hold what a QUIC stream cannot take yet.
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/http3/detail/fields.hpp>
#include <vtr/http3/detail/stream_record.hpp>

namespace vtr::http3 {

namespace {
// A final status, the only kind respond and respond_head send (RFC 9114 4.1: interim
// responses are not offered; RFC 9110 15: three digits, 1xx to 5xx).
constexpr bool final_status(std::uint16_t status) noexcept {
  return status >= 200 && status <= 599;
}
} // namespace

std::expected<std::size_t, quic::stream_error>
server_connection::to_quic(quic::stream_id id, std::span<const std::byte> bytes,
                           io::write_mode mode) noexcept {
  const auto taken = quic_->write(id, bytes, mode);
  took_more_ |= mode == io::more && taken.value_or(0) != 0;
  return taken;
}

bool server_connection::queue(quic::stream_id id, detail::byte_queue& q,
                              std::span<const std::byte> bytes, io::write_level level) noexcept {
  if (&q == &encoder_out_)
    encoder_written_ += bytes.size();
  if (q.empty()) {
    const auto w = to_quic(id, bytes, level);
    if (!w) {
      if (w.error() == quic::stream_error::no_memory)
        fail(error_code::internal_error); // these streams are the connection's own
      return false;
    }
    bytes = bytes.subspan(*w);
    if (bytes.empty())
      return true;
  }
  if (q.append(bytes))
    return true;
  ++stats_.memory_refusals;
  return false;
}

bool server_connection::flush(quic::stream_id id, detail::byte_queue& q, io::write_mode mode,
                              std::uint64_t& out_taken) noexcept {
  if (q.empty())
    return true;
  const auto w = to_quic(id, q.bytes(), mode);
  if (!w)
    return w.error() != quic::stream_error::no_memory;
  q.consume(*w);
  out_taken += *w;
  return true;
}

bool server_connection::flush_out(stream_record& s) noexcept {
  const io::write_level level = s.more ? io::more : io::flush;
  return flush(s.id, s.out, s.out_fin ? io::flush | io::end : level, s.out_taken);
}

void server_connection::send_now(quic::stream_id stream) noexcept {
  if (stream_record* const s = find(stream); s != nullptr)
    s->more = false;
  if (!closed_)
    quic_->release_held();
}

void server_connection::flush_all() noexcept {
  // No write here lacks a ring: a stream with bytes queued waits for room, and QUIC leaves the
  // ring to a writer that waits until poll_event() tells it, after which this comes at once.
  std::uint64_t taken = 0;
  if (started_) {
    (void)flush(control_, control_out_, io::flush, taken);
    (void)flush(encoder_stream_, encoder_out_, io::flush, taken);
    (void)flush(decoder_stream_, decoder_out_, io::flush, taken);
  }
  for (stream_record* s = streams_; s != nullptr;) {
    stream_record* next = s->next;
    if (!s->out.empty()) {
      (void)flush_out(*s);
      maybe_retire(*s);
    }
    s = next;
  }
}

// A request whose response is all with QUIC, whose input is read (or refused) and which
// the caller has released needs no record; once the stall deadline is watched, not until
// the peer has acknowledged the response either (expire_stalled times it, and retires the
// record then). A pulled body not read to its end is refused then (STOP_SENDING
// H3_NO_ERROR, 4.1.2).
void server_connection::maybe_retire(stream_record& s) noexcept {
  if (s.at == stream_record::phase::answered && !s.claimed && s.pulled && !s.gone)
    refuse_rest(s, error_code::no_error);
  if (s.at == stream_record::phase::answered && !s.claimed && s.out.empty() &&
      (s.fin_read || s.stopped) && (!stall_watched_ || quic_->unacknowledged(s.id) == 0))
    remove(&s);
}

void server_connection::write_decoder_stream(std::span<const std::byte> bytes) noexcept {
  if (!started_ || !queue(decoder_stream_, decoder_out_, bytes))
    fail(error_code::internal_error);
  else if (decoder_out_.size() > cfg_.decoder_backlog)
    fail(error_code::excessive_load); // config::decoder_backlog
}

void server_connection::stream_error(stream_record& s, error_code e) noexcept {
  ++stats_.stream_errors;
  refuse_rest(s, e);
  (void)quic_->reset_stream(s.id, code(e));
  if (s.claimed) { // the caller's still: kept, gone, until release()
    abandon_reading(s);
    s.out.release();
    s.out_fin = false;
    s.gone = true;
    s.at = stream_record::phase::answered;
    return;
  }
  remove(&s);
}

// An answer without the caller: the status and no content; the rest of the request is
// refused with STOP_SENDING H3_NO_ERROR (4.1.2). False when the record is gone. A claimed
// (pulled) request's trailers that cannot be read reset the stream instead: its response
// is the caller's.
bool server_connection::answer_here(stream_record& s, std::uint16_t status) noexcept {
  if (s.claimed) {
    stream_error(s, status == 503 ? error_code::internal_error : error_code::excessive_load);
    return false;
  }
  ++stats_.answered_here;
  if (!encode_response(s, status, {}, {}, false)) {
    stream_error(s, error_code::internal_error);
    return false;
  }
  refuse_rest(s, error_code::no_error);
  const quic::stream_id id = s.id;
  maybe_retire(s);
  return find(id) != nullptr;
}

bool server_connection::encode_head(stream_record& s, std::uint16_t status,
                                    std::span<const http::field> fields,
                                    std::uint64_t content_length, std::size_t after) noexcept {
  const bool trailer = status == 0; // a trailer section: no :status, no framing
  const bool no_content = status < 200 || status == 204 || status == 304;
  const bool with_length = !no_content && content_length != unknown_length;
  // :status is exactly three digits (4.3.2).
  const char digits[3] = {static_cast<char>('0' + status / 100 % 10),
                          static_cast<char>('0' + status / 10 % 10),
                          static_cast<char>('0' + status % 10)};
  char length[20];
  std::size_t length_size = 0;
  for (std::uint64_t v = content_length; with_length; v /= 10) {
    length[length_size++] = static_cast<char>('0' + v % 10);
    if (v < 10)
      break;
  }
  for (std::size_t i = 0; i < length_size / 2; ++i)
    std::swap(length[i], length[length_size - 1 - i]);
  // The framing is ours, and connection-specific fields do not exist here (4.2): both
  // matched in any case, since a caller's names may be HTTP/1.1's.
  auto sent = [](const http::field& f) {
    return !f.name.empty() && f.name[0] != ':' && !detail::connection_specific_any_case(f.name) &&
           !detail::equal_any_case(f.name, "content-length") && detail::valid_value(f.value);
  };
  const std::string_view status_text(digits, 3), length_text(length, length_size);
  std::size_t room = trailer ? 0 : qpack::encoder::max_line_size(":status", status_text);
  // 4.2.2: the section's size as the peer counts it (each line's name and value and 32),
  // never past its SETTINGS_MAX_FIELD_SECTION_SIZE.
  constexpr std::uint64_t line_overhead = 32; // RFC 9204 3.2.1's entry size
  std::uint64_t list_size = trailer ? 0 : 7 + 3 + line_overhead;
  for (const http::field& f : fields)
    if (sent(f)) {
      room += qpack::encoder::max_line_size(f.name, f.value);
      list_size += f.name.size() + f.value.size() + line_overhead;
    }
  if (with_length) {
    room += qpack::encoder::max_line_size("content-length", length_text);
    list_size += 14 + length_size + line_overhead;
  }
  if (list_size > peer_.max_field_section_size) {
    ++stats_.oversized_sections;
    return false;
  }
  // Every buffer the response needs, before the encoder's table changes: a refusal leaves
  // QPACK's state as it was, and only this response fails.
  detail::byte_queue lines(*memory_), instructions(*memory_);
  if (lines.reserve(room) == nullptr || instructions.reserve(room) == nullptr ||
      encoder_out_.reserve(room) == nullptr ||
      s.out.reserve(max_frame_header_size + qpack::encoder::max_prefix_size + room + after) ==
          nullptr) {
    ++stats_.memory_refusals;
    return false;
  }
  encoder_.begin_section(s.id);
  // RFC 9204 2.1.1.1, 7.3: while the encoder stream holds instructions QUIC has no credit
  // for, nothing more is inserted (the queue stays as long as it is), and the section
  // refers to what the table holds or is literal; inserts resume once it drains.
  const qpack::indexing mode =
      encoder_out_.empty() ? qpack::indexing::incremental : qpack::indexing::without;
  auto line = [&](std::string_view name, std::string_view value) {
    const std::size_t most = qpack::encoder::max_line_size(name, value);
    const qpack::written w =
        encoder_.encode(lines.reserve(most), instructions.reserve(most), name, value, mode);
    lines.commit(w.section);
    instructions.commit(w.stream);
  };
  if (!trailer)
    line(":status", status_text);
  for (const http::field& f : fields) // the encoder lowercases names (RFC 9114 4.2)
    if (sent(f))
      line(f.name, f.value);
  if (with_length)
    line("content-length", length_text);
  std::byte prefix[qpack::encoder::max_prefix_size];
  const std::uint64_t blocking = encoder_.stats().blocking;
  const std::size_t prefix_size = encoder_.end_section(prefix);
  std::byte header[max_frame_header_size];
  const std::size_t header_size =
      write_frame_header(header, frame_type::headers, prefix_size + lines.size());
  // The encoder's instructions go out first; the peer blocks on them if it must (RFC
  // 9204 2.1.2 bounds how many streams do).
  // Neither queue allocates: both hold the room reserved above. QUIC refuses the write
  // only once the peer stopped our encoder stream, whose event already closed this.
  if (!instructions.empty() &&
      !queue(encoder_stream_, encoder_out_, instructions.bytes(), s.more ? io::more : io::flush)) {
    fail(error_code::closed_critical_stream);
    return false;
  }
  if (encoder_.stats().blocking != blocking)
    s.inserts_end = encoder_written_;
  // The head into the stream's queue (its room reserved above), `after` octets left free.
  (void)s.out.append({header, header_size});
  (void)s.out.append({prefix, prefix_size});
  (void)s.out.append(lines.bytes());
  return true;
}

bool server_connection::encode_response(stream_record& s, std::uint16_t status,
                                        std::span<const http::field> fields,
                                        std::span<const std::byte> body, bool head_only) noexcept {
  const bool no_content = status < 200 || status == 204 || status == 304;
  const bool with_body = !no_content && !head_only && !body.empty();
  std::byte data_header[max_frame_header_size];
  const std::size_t data_header_size =
      with_body ? write_frame_header(data_header, frame_type::data, body.size()) : 0;
  if (!encode_head(s, status, fields, body.size(), with_body ? data_header_size + body.size() : 0))
    return false;
  // Neither append allocates: encode_head reserved their room.
  (void)s.out.append({data_header, data_header_size});
  if (with_body)
    (void)s.out.append(body);
  s.out_fin = true;
  s.at = stream_record::phase::answered;
  return flush_out(s);
}

bool server_connection::respond(quic::stream_id stream, std::uint16_t status,
                                std::span<const http::field> fields,
                                std::span<const std::byte> body) noexcept {
  VTR_ASSERT(final_status(status)); // a contract: a 1xx would end the stream unanswered
  stream_record* s = find(stream);
  if (s == nullptr || !s->unanswered() || s->gone || closed_)
    return false;
  if (!encode_response(*s, status, fields, body, s->head_request)) {
    stream_error(*s, error_code::internal_error);
    return false;
  }
  ++stats_.responses;
  s->claimed = false;
  maybe_retire(*s);
  return true;
}

bool server_connection::respond_head(quic::stream_id stream, std::uint16_t status,
                                     std::span<const http::field> fields,
                                     std::uint64_t content_length, bool end,
                                     io::write_level level) noexcept {
  VTR_ASSERT(final_status(status)); // a contract: a 1xx would end the stream unanswered
  stream_record* s = find(stream);
  if (s == nullptr || !s->unanswered() || s->gone || closed_)
    return false;
  s->more = level == io::more;
  if (!encode_head(*s, status, fields, content_length, 0))
    return false;
  ++stats_.responses;
  // A response without content (RFC 9110 6.4.1): mirrored in http2's
  // `detail/server_answer.hpp` (server_connection::answer's `end`): change both.
  s->no_content = s->head_request || status < 200 || status == 204 || status == 304;
  if (end || s->no_content) {
    s->out_fin = true;
    s->at = stream_record::phase::answered;
  } else {
    s->at = stream_record::phase::responding;
  }
  return send_out(*s);
}

// The caller's response, as far as it goes now. Without memory to send it the stream is
// reset: what waits has nobody to wake it later.
bool server_connection::send_out(stream_record& s) noexcept {
  if (flush_out(s))
    return true;
  stream_error(s, error_code::internal_error);
  return false;
}

bool server_connection::respond_data(quic::stream_id stream, std::span<const std::byte> body,
                                     bool end, io::write_level level) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr || s->at != stream_record::phase::responding || s->gone || closed_)
    return false;
  s->more = level == io::more;
  if (s->no_content || body.empty()) {
    // Nothing to frame: at most the stream's end.
  } else {
    std::byte header[max_frame_header_size];
    const std::size_t header_size = write_frame_header(header, frame_type::data, body.size());
    if (s->out.reserve(header_size + body.size()) == nullptr) {
      ++stats_.memory_refusals;
      return false;
    }
    (void)s->out.append({header, header_size});
    (void)s->out.append(body);
  }
  if (end) {
    s->out_fin = true;
    s->at = stream_record::phase::answered;
  }
  if (!s->out.empty())
    return send_out(*s);
  if (end)
    (void)quic_->write(s->id, {}, io::flush | io::end);
  return true;
}

bool server_connection::respond_trailers(quic::stream_id stream,
                                         std::span<const http::field> trailers) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr || s->gone || closed_ || s->at != stream_record::phase::responding)
    return false;
  if (trailers.empty()) // (a response without content ended with its head: not responding)
    return respond_data(stream, {}, true);
  s->more = false;
  if (!encode_head(*s, 0, trailers, unknown_length, 0))
    return false;
  s->out_fin = true;
  s->at = stream_record::phase::answered;
  return send_out(*s);
}

std::size_t server_connection::pending_output(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  return s != nullptr ? s->out.size() : 0;
}

stall_sweep server_connection::expire_stalled(time::instant now, time::duration limit) noexcept {
  stall_sweep sweep;
  if (closed_)
    return sweep;
  stall_watched_ = true;
  for (stream_record* s = streams_; s != nullptr;) {
    stream_record* const next = s->next;
    const bool request = s->kind == stream_record::role::request && !s->gone;
    const std::uint64_t unacked = request ? quic_->unacknowledged(s->id) : 0;
    if (!request || (s->out.empty() && unacked == 0)) {
      s->stall_until = {}; // nothing waits on QUIC or the peer: no deadline
      if (request && s->at == stream_record::phase::answered && !s->claimed)
        maybe_retire(*s); // kept for its acknowledgment, which came
      s = next;
      continue;
    }
    if (s->stall_until == time::instant{} || s->out_taken != s->stall_mark ||
        unacked != s->stall_unacked) {
      s->stall_mark = s->out_taken; // started, or restarted by progress
      s->stall_unacked = unacked;
      s->stall_until = now + limit;
    } else if (now >= s->stall_until) {
      ++sweep.expired;
      if (s->claimed) { // the caller's still: reset, kept until release()
        s->stalled = true;
        drop_claimed(*s);
      } else {
        (void)quic_->reset_stream(s->id, code(error_code::request_cancelled));
        remove(s);
      }
      s = next;
      continue;
    }
    if (s->stall_until != time::instant{} && s->stall_until < sweep.next)
      sweep.next = s->stall_until;
    s = next;
  }
  return sweep;
}

bool server_connection::response_ended(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  return s != nullptr && s->at == stream_record::phase::answered && !s->gone;
}

bool server_connection::response_lost(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  return s == nullptr || s->gone || closed_;
}

std::uint64_t server_connection::inserts_owed(quic::stream_id stream,
                                              bool acknowledged) const noexcept {
  const stream_record* s = find(stream);
  if (s == nullptr || s->inserts_end == 0)
    return 0;
  const std::uint64_t pending =
      encoder_out_.size() +
      (acknowledged ? quic_->unacknowledged(encoder_stream_) : quic_->unsent(encoder_stream_));
  const std::uint64_t arrived = encoder_written_ - pending;
  return s->inserts_end > arrived ? s->inserts_end - arrived : 0;
}

void server_connection::release(quic::stream_id stream) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr || !s->claimed)
    return;
  s->claimed = false;
  // Closed: the QUIC connection is not touched again (its slot may serve another).
  if (s->gone || closed_) {
    remove(s);
    return;
  }
  if (s->at != stream_record::phase::answered) {
    stream_error(*s, error_code::request_cancelled);
    return;
  }
  maybe_retire(*s);
}

void server_connection::abandon(quic::stream_id stream, error_code e) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr)
    return;
  s->claimed = false; // released: stream_error removes it
  if (s->gone || closed_)
    remove(s);
  else
    stream_error(*s, e);
}

void server_connection::reset(quic::stream_id stream, error_code e) noexcept {
  stream_record* s = find(stream);
  if (s == nullptr)
    return;
  if (!s->claimed) {
    abandon(stream, e);
    return;
  }
  if (!s->gone && !closed_) {
    // The client may be waiting to send more, and its stream would never end (RFC 9000 3.5).
    refuse_rest(*s, e);
    (void)quic_->reset_stream(s->id, code(e));
  }
  abandon_reading(*s); // kept for the caller, its input no longer read
  s->out.release();
  s->out_fin = false;
  s->gone = true;
  s->at = stream_record::phase::answered;
}

const http::request_head* server_connection::request_head(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  return s != nullptr && (s->claimed || s->at == stream_record::phase::offered) ? &s->head
                                                                                : nullptr;
}

std::span<const std::byte> server_connection::request_body(quic::stream_id stream) const noexcept {
  const stream_record* s = find(stream);
  if (s == nullptr || !(s->claimed || s->at == stream_record::phase::offered))
    return {};
  return {s->body, s->body_size};
}

alloc::arena* server_connection::request_arena(quic::stream_id stream) noexcept {
  stream_record* s = find(stream);
  return s != nullptr ? &s->arena : nullptr;
}

} // namespace vtr::http3
