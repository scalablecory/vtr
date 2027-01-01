// server_connection (connection.hpp): setup, the QUIC events, the stream records, the
// peer's unidirectional streams (type, control frames, QPACK instructions) and closing.
#include <algorithm>
#include <cstring>
#include <new>
#include <vtr/core/panic.hpp>
#include <vtr/http3/detail/stream_record.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::http3 {

namespace {

// The most a read takes at once from a QUIC stream.
constexpr std::size_t read_chunk = 2048;

} // namespace

server_connection::server_connection(quic::connection& quic, alloc::arena_memory& memory,
                                     const config& cfg) noexcept
    : quic_(&quic), memory_(&memory), cfg_(cfg), control_out_(memory), encoder_out_(memory),
      decoder_out_(memory), encoder_in_(memory), decoder_in_(memory) {
  VTR_ASSERT(cfg.valid()); // a contract: the composition's configuration
}

server_connection::~server_connection() {
  while (streams_ != nullptr)
    free_record(streams_);
  if (tables_ != nullptr)
    memory_->give(memory_->ctx, tables_, tables_size_, alignof(std::max_align_t));
}

// The QPACK tables, the decoder's scratch and the encoder's records, in one heap block:
// decoder bytes and slots, encoder bytes and slots, scratch, records.
void server_connection::start() noexcept {
  if (started_)
    return;
  started_ = true;
  using slot = qpack::dynamic_table::slot;
  // config::valid bounds both capacities to an eighth of std::size_t.
  const auto dec_bytes = static_cast<std::size_t>(cfg_.qpack_max_table_capacity);
  const std::size_t dec_slots = dec_bytes / qpack::entry_overhead;
  const auto enc_bytes = static_cast<std::size_t>(cfg_.encoder_table_capacity);
  const std::size_t enc_slots = enc_bytes / qpack::entry_overhead;
  const std::size_t records = cfg_.encoder_sections;
  auto round = [](std::size_t n) { return (n + 15) & ~std::size_t{15}; };
  const std::size_t size = round(dec_slots * sizeof(slot)) + round(enc_slots * sizeof(slot)) +
                           round(records * sizeof(qpack::section_record)) + round(dec_bytes) +
                           round(enc_bytes) + round(dec_bytes);
  if (size != 0) {
    tables_ = memory_->take(memory_->ctx, size, alignof(std::max_align_t));
    if (tables_ == nullptr) {
      ++stats_.memory_refusals;
      fail(error_code::internal_error);
      return;
    }
    tables_size_ = size;
  }
  auto* at = static_cast<std::byte*>(tables_);
  auto carve = [&](std::size_t n) {
    std::byte* p = at;
    at += round(n);
    return p;
  };
  auto* dslots = reinterpret_cast<slot*>(carve(dec_slots * sizeof(slot)));
  auto* eslots = reinterpret_cast<slot*>(carve(enc_slots * sizeof(slot)));
  auto* recs =
      reinterpret_cast<qpack::section_record*>(carve(records * sizeof(qpack::section_record)));
  for (std::size_t i = 0; i < dec_slots; ++i)
    new (dslots + i) slot{};
  for (std::size_t i = 0; i < enc_slots; ++i)
    new (eslots + i) slot{};
  for (std::size_t i = 0; i < records; ++i)
    new (recs + i) qpack::section_record{};
  auto* dbytes = reinterpret_cast<char*>(carve(dec_bytes));
  auto* ebytes = reinterpret_cast<char*>(carve(enc_bytes));
  auto* scratch = reinterpret_cast<char*>(carve(dec_bytes));
  decoder_table_ = qpack::dynamic_table({dbytes, dec_bytes}, {dslots, dec_slots});
  encoder_table_ = qpack::dynamic_table({ebytes, enc_bytes}, {eslots, enc_slots});
  decoder_ = qpack::decoder(decoder_table_, {scratch, dec_bytes});
  encoder_ = qpack::encoder(encoder_table_, {recs, records});

  // Our three streams, each starting with its type (6.2), control's with SETTINGS.
  const auto c = quic_->open_stream(quic::stream_kind::uni);
  const auto e = quic_->open_stream(quic::stream_kind::uni);
  const auto d = quic_->open_stream(quic::stream_kind::uni);
  if (!c || !e || !d) {
    fail(error_code::stream_creation_error); // the peer allowed fewer than three
    return;
  }
  control_ = *c;
  encoder_stream_ = *e;
  decoder_stream_ = *d;
  const settings ours{.max_field_section_size = cfg_.max_field_section_size,
                      .qpack_max_table_capacity = cfg_.qpack_max_table_capacity,
                      .qpack_blocked_streams = cfg_.qpack_blocked_streams};
  std::byte first[1 + 64];
  first[0] = static_cast<std::byte>(stream_type::control);
  const std::size_t n = 1 + write_settings(first + 1, ours);
  const std::byte enc_type[1] = {static_cast<std::byte>(stream_type::qpack_encoder)};
  const std::byte dec_type[1] = {static_cast<std::byte>(stream_type::qpack_decoder)};
  if (!queue(control_, control_out_, {first, n}, false) ||
      !queue(encoder_stream_, encoder_out_, enc_type, false) ||
      !queue(decoder_stream_, decoder_out_, dec_type, false))
    fail(error_code::internal_error);
}

server_connection::stream_record* server_connection::find(quic::stream_id id) const noexcept {
  for (stream_record* s = streams_; s != nullptr; s = s->next)
    if (s->id == id)
      return s;
  return nullptr;
}

server_connection::stream_record* server_connection::add(quic::stream_id id) noexcept {
  void* p = memory_->take(memory_->ctx, sizeof(stream_record), alignof(stream_record));
  if (p == nullptr) {
    ++stats_.memory_refusals;
    return nullptr;
  }
  auto* s = new (p) stream_record(id, *memory_);
  s->next = streams_;
  streams_ = s;
  return s;
}

void server_connection::remove(stream_record* s) noexcept {
  if (!closed_)
    refuse_rest(*s, error_code::request_cancelled);
  abandon_reading(*s);
  free_record(s);
}

void server_connection::refuse_rest(stream_record& s, error_code e) noexcept {
  if (s.fin_read || s.stopped)
    return;
  (void)quic_->stop_sending(s.id, code(e));
  s.stopped = true;
}

void server_connection::abandon_reading(stream_record& s) noexcept {
  if (s.kind != stream_record::role::request || s.reading_abandoned)
    return;
  s.reading_abandoned = true;
  if (s.blocked) {
    s.blocked = false;
    --blocked_;
  }
  s.section.release();
  const bool undecoded = s.section_unread || !s.fin_read || !s.held.empty();
  s.section_unread = false;
  if (undecoded && cfg_.qpack_max_table_capacity != 0 && !closed_) {
    std::byte out[qpack::decoder::max_instruction_size];
    write_decoder_stream({out, qpack::decoder::stream_cancellation(out, s.id)});
  }
}

void server_connection::free_record(stream_record* s) noexcept {
  for (stream_record** p = &streams_; *p != nullptr; p = &(*p)->next)
    if (*p == s) {
      *p = s->next;
      break;
    }
  for (stream_record** p = &ready_head_; *p != nullptr; p = &(*p)->ready)
    if (*p == s) {
      *p = s->ready;
      if (ready_tail_ == s) {
        ready_tail_ = nullptr;
        for (stream_record* r = ready_head_; r != nullptr; r = r->ready)
          ready_tail_ = r;
      }
      break;
    }
  if (s->blocked)
    --blocked_;
  s->~stream_record();
  memory_->give(memory_->ctx, s, sizeof(stream_record), alignof(stream_record));
}

void server_connection::fail(error_code e) noexcept {
  if (closed_)
    return;
  closed_ = true;
  close_ = e;
  quic_->close(code(e));
}

void server_connection::on_quic_event(const quic::event& happened) noexcept {
  if (closed_ && happened.kind != quic::event_kind::closed)
    return;
  switch (happened.kind) {
  case quic::event_kind::connected:
    start();
    break;
  case quic::event_kind::stream_opened: {
    if (quic::is_server_initiated(happened.stream))
      break;
    if (!quic::is_uni(happened.stream)) {
      next_request_ = std::max(next_request_, happened.stream + 4);
      if (goaway_sent_ && happened.stream >= goaway_id_) { // 5.2: rejected, never processed
        (void)quic_->stop_sending(happened.stream, code(error_code::request_rejected));
        (void)quic_->reset_stream(happened.stream, code(error_code::request_rejected));
        break;
      }
    }
    stream_record* s = add(happened.stream);
    if (s == nullptr) {
      // No memory for the stream's record: a request is refused at once (H3_REQUEST_
      // REJECTED: never processed); a unidirectional stream cannot be, so the connection
      // closes.
      if (quic::is_uni(happened.stream)) {
        fail(error_code::internal_error);
      } else {
        (void)quic_->stop_sending(happened.stream, code(error_code::request_rejected));
        (void)quic_->reset_stream(happened.stream, code(error_code::request_rejected));
      }
      break;
    }
    s->kind = quic::is_uni(happened.stream) ? stream_record::role::uni_untyped
                                            : stream_record::role::request;
    break;
  }
  case quic::event_kind::readable:
    if (stream_record* s = find(happened.stream))
      on_readable(*s);
    else
      while (true) { // a stream no record reads: its bytes are dropped
        std::byte buf[read_chunk];
        bool fin = false;
        const auto r = quic_->read(happened.stream, buf, fin);
        if (!r || *r == 0)
          break;
      }
    break;
  case quic::event_kind::writable:
    flush_all();
    break;
  case quic::event_kind::stream_reset:
    on_peer_reset(happened.stream);
    break;
  case quic::event_kind::stop_sending:
    // QUIC has reset the stream; a request's response is dropped with its record.
    if (happened.stream == control_ || happened.stream == encoder_stream_ ||
        happened.stream == decoder_stream_) {
      fail(error_code::closed_critical_stream); // 6.2.1: ours must stay open
    } else if (stream_record* s = find(happened.stream)) {
      s->out.release();
      s->out_fin = false;
      if (s->claimed)
        drop_claimed(*s);
      else if (s->at == stream_record::phase::offered || s->at == stream_record::phase::answered ||
               s->pulled)
        remove(s); // offered (a pulled one at its head) and not yet taken: gone with it
      else {
        // The response can no longer go: nor is the request offered, a section waiting on
        // the encoder stream dropped with its references (abandon_reading); the rest of the
        // input is read to its end and dropped, and the record goes with it (maybe_retire).
        abandon_reading(*s);
        s->at = stream_record::phase::answered;
      }
    }
    break;
  case quic::event_kind::closed:
    closed_ = true;
    break;
  default:
    break;
  }
}

bool server_connection::poll(event& out) noexcept {
  if (closed_) {
    if (close_reported_)
      return false;
    close_reported_ = true;
    out = {event_kind::closed, 0};
    return true;
  }
  stream_record* s = ready_head_;
  if (s == nullptr)
    return false;
  ready_head_ = s->ready;
  if (ready_head_ == nullptr)
    ready_tail_ = nullptr;
  s->ready = nullptr;
  if (s->claimed) { // listed again by drop_claimed, or by note_body
    out = {s->gone ? (s->stalled ? event_kind::stalled : event_kind::reset) : event_kind::body,
           s->id};
    return true;
  }
  s->claimed = true;
  if (s->pulled && !s->has_content_length) // how the pulled body is framed (the header)
    s->head.body =
        s->fin_read && s->held.empty() && !s->frames.in_payload() && s->frames.held() == 0
            ? http::framing::none
            : http::framing::chunked;
  if (!s->regathered)
    ++stats_.requests;
  out = {event_kind::request, s->id};
  return true;
}

// A claimed request's stream that the peer reset or stopped: our side is reset unless its
// whole response already went (H3_REQUEST_CANCELLED), the output dropped, and the caller
// told through poll; the record stays until release.
void server_connection::drop_claimed(stream_record& s) noexcept {
  if (s.gone)
    return;
  const bool sent = s.at == stream_record::phase::answered && s.out.empty() && s.out_fin;
  if (!sent)
    (void)quic_->reset_stream(s.id, code(error_code::request_cancelled));
  refuse_rest(s, error_code::request_cancelled);
  abandon_reading(s); // kept for the caller, its input no longer read
  s.out.release();
  s.out_fin = false;
  s.gone = true;
  s.at = stream_record::phase::answered;
  list_ready(s);
}

void server_connection::on_readable(stream_record& s) noexcept {
  if (s.kind == stream_record::role::request)
    read_request(s);
  else
    read_uni(s);
}

// 6.2: a unidirectional stream starts with its type.
bool server_connection::uni_type(stream_record& s, std::span<const std::byte>& in) noexcept {
  while (!in.empty()) {
    s.type_bytes[s.type_have++] = in.front();
    in = in.subspan(1);
    const std::size_t want = std::size_t{1} << (static_cast<std::uint8_t>(s.type_bytes[0]) >> 6);
    if (s.type_have < want)
      continue;
    quic::reader r(std::span<const std::byte>(s.type_bytes.data(), s.type_have));
    std::uint64_t type = 0;
    (void)r.varint(type);
    int which = -1;
    if (type == stream_type::control)
      which = static_cast<int>(critical::control);
    else if (type == stream_type::qpack_encoder)
      which = static_cast<int>(critical::encoder);
    else if (type == stream_type::qpack_decoder)
      which = static_cast<int>(critical::decoder);
    if (which >= 0) {
      if (peer_critical_[which]) {
        fail(error_code::stream_creation_error); // 6.2.1, RFC 9204 4.2: one of each
        return false;
      }
      peer_critical_[which] = true;
      s.kind = which == 0   ? stream_record::role::control
               : which == 1 ? stream_record::role::encoder
                            : stream_record::role::decoder;
    } else if (type == stream_type::push) {
      fail(error_code::stream_creation_error); // 6.2.2: only a server pushes
      return false;
    } else {
      // 6.2.3: an unknown type (a reserved one too) is read no further.
      ++stats_.refused_streams;
      (void)quic_->stop_sending(s.id, code(error_code::stream_creation_error));
      s.kind = stream_record::role::ignored;
    }
    return true;
  }
  return true;
}

void server_connection::read_uni(stream_record& s) noexcept {
  while (!closed_) {
    std::byte buf[read_chunk];
    bool fin = false;
    const auto r = quic_->read(s.id, buf, fin);
    if (!r)
      return;
    std::span<const std::byte> in(buf, *r);
    if (s.kind == stream_record::role::uni_untyped && !uni_type(s, in))
      return;
    switch (s.kind) {
    case stream_record::role::control:
      control_bytes(in);
      break;
    case stream_record::role::encoder:
      encoder_bytes(in);
      break;
    case stream_record::role::decoder:
      decoder_bytes(in);
      break;
    default:
      break; // ignored, or still untyped
    }
    if (closed_)
      return;
    if (fin) {
      if (s.kind == stream_record::role::control || s.kind == stream_record::role::encoder ||
          s.kind == stream_record::role::decoder) {
        critical_closed();
        return;
      }
      remove(&s);
      return;
    }
    if (*r == 0)
      return;
  }
}

void server_connection::critical_closed() noexcept {
  fail(error_code::closed_critical_stream); // 6.2.1; RFC 9204 4.2
}

// The peer's control stream (6.2.1, 7.2): frames, SETTINGS first.
void server_connection::control_bytes(std::span<const std::byte> in) noexcept {
  while (!in.empty() && !closed_) {
    const frame_piece piece = control_frames_.next(in);
    in = in.subspan(piece.used);
    if (piece.what == frame_piece::kind::more)
      break;
    if (piece.what == frame_piece::kind::header) {
      control_have_ = 0;
      if (!have_peer_settings_ && piece.type != frame_type::settings)
        return fail(error_code::missing_settings);
      if (piece.type == frame_type::settings && have_peer_settings_)
        return fail(error_code::frame_unexpected); // 7.2.4: once
      if (piece.type == frame_type::data || piece.type == frame_type::headers ||
          piece.type == frame_type::push_promise || reserved_http2_frame(piece.type))
        return fail(error_code::frame_unexpected); // 7.2.1, 7.2.2, 7.2.5, 7.2.8
      if (piece.type == frame_type::goaway || piece.type == frame_type::max_push_id ||
          piece.type == frame_type::cancel_push) {
        if (piece.length == 0 || piece.length > 8)
          return fail(error_code::frame_error); // 7.1: one integer
      } else if (piece.type != frame_type::settings) {
        ++stats_.skipped_frames; // 9: unknown types are ignored
      }
      if (piece.last) {
        if (piece.type == frame_type::settings)
          settings_bytes({}, true);
        else
          control_frame_end(piece.type);
      }
      continue;
    }
    const std::uint64_t type = piece.type;
    if (type == frame_type::settings) {
      settings_bytes(piece.bytes, piece.last);
    } else if (type == frame_type::goaway || type == frame_type::max_push_id ||
               type == frame_type::cancel_push) {
      std::memcpy(control_payload_ + control_have_, piece.bytes.data(), piece.bytes.size());
      control_have_ = static_cast<std::uint8_t>(control_have_ + piece.bytes.size());
      if (piece.last)
        control_frame_end(type);
    }
  }
}

// SETTINGS' identifier and value pairs, each applied when whole; a frame that ends inside
// one is H3_FRAME_ERROR (7.2.4).
void server_connection::settings_bytes(std::span<const std::byte> payload, bool last) noexcept {
  while (!payload.empty()) {
    const std::size_t take =
        std::min(payload.size(), sizeof(control_payload_) - std::size_t{control_have_});
    std::memcpy(control_payload_ + control_have_, payload.data(), take);
    control_have_ = static_cast<std::uint8_t>(control_have_ + take);
    payload = payload.subspan(take);
    for (;;) {
      quic::reader r(std::span<const std::byte>(control_payload_, control_have_));
      std::uint64_t id = 0, value = 0;
      if (!r.varint(id) || !r.varint(value))
        break;
      if (apply_setting(peer_, id, value, peer_seen_) != error_code::no_error)
        return fail(error_code::settings_error);
      const std::size_t used = r.position();
      std::memmove(control_payload_, control_payload_ + used, control_have_ - used);
      control_have_ = static_cast<std::uint8_t>(control_have_ - used);
    }
  }
  if (!last)
    return;
  if (control_have_ != 0)
    return fail(error_code::frame_error);
  have_peer_settings_ = true;
  // Our encoder now knows the peer's table (RFC 9204 3.2.3), unless a section went out
  // already with the static table only (configure comes before the first section).
  if (started_ && encoder_.stats().sections == 0) {
    std::byte out[16];
    const std::size_t n =
        encoder_.configure(out, peer_.qpack_max_table_capacity, peer_.qpack_blocked_streams);
    if (n != 0 && !queue(encoder_stream_, encoder_out_, {out, n}, false))
      fail(error_code::internal_error);
  }
}

void server_connection::control_frame_end(std::uint64_t type) noexcept {
  std::uint64_t value = 0;
  if (type == frame_type::goaway || type == frame_type::max_push_id ||
      type == frame_type::cancel_push) {
    if (!read_integer_payload({control_payload_, control_have_}, value))
      return fail(error_code::frame_error);
  }
  control_have_ = 0;
  if (type == frame_type::goaway) {
    if (value > peer_goaway_)
      return fail(error_code::id_error); // 5.2: the identifier never grows
    peer_goaway_ = value;
  } else if (type == frame_type::max_push_id) {
    if (have_max_push_id_ && value < max_push_id_)
      return fail(error_code::id_error); // 7.2.7: never shrinks
    have_max_push_id_ = true;
    max_push_id_ = value;
  } else if (type == frame_type::cancel_push) {
    return fail(error_code::id_error); // 7.2.3: no push was promised
  }
}

// The peer's encoder stream: whole instructions applied, a partial one held; then the
// sections it unblocks, and an Insert Count Increment for what no acknowledgment covers.
void server_connection::encoder_bytes(std::span<const std::byte> in) noexcept {
  std::span<const std::byte> all = in;
  if (!encoder_in_.empty()) {
    if (!encoder_in_.append(in)) {
      ++stats_.memory_refusals;
      return fail(error_code::internal_error);
    }
    all = encoder_in_.bytes();
  }
  const auto used = decoder_.on_encoder_stream(all);
  if (!used)
    return fail(error_code::qpack_encoder_stream_error);
  if (encoder_in_.empty()) {
    if (*used < all.size() && !encoder_in_.append(all.subspan(*used))) {
      ++stats_.memory_refusals;
      return fail(error_code::internal_error);
    }
  } else {
    encoder_in_.consume(*used);
  }
  retry_blocked();
  if (closed_)
    return;
  std::byte out[qpack::decoder::max_instruction_size];
  const std::size_t n = decoder_.insert_count_increment(out);
  if (n != 0)
    write_decoder_stream({out, n});
}

void server_connection::decoder_bytes(std::span<const std::byte> in) noexcept {
  std::span<const std::byte> all = in;
  if (!decoder_in_.empty()) {
    if (!decoder_in_.append(in)) {
      ++stats_.memory_refusals;
      return fail(error_code::internal_error);
    }
    all = decoder_in_.bytes();
  }
  const auto used = encoder_.on_decoder_stream(all);
  if (!used)
    return fail(error_code::qpack_decoder_stream_error);
  if (decoder_in_.empty()) {
    if (*used < all.size() && !decoder_in_.append(all.subspan(*used))) {
      ++stats_.memory_refusals;
      return fail(error_code::internal_error);
    }
  } else {
    decoder_in_.consume(*used);
  }
}

void server_connection::on_peer_reset(quic::stream_id id) noexcept {
  // The reset read: QUIC frees the stream's receiving side only then, and gives its credit
  // back to the peer (RFC 9000 4.6), whatever the record below does.
  bool fin = false;
  (void)quic_->read(id, {}, fin);
  stream_record* s = find(id);
  if (s == nullptr)
    return;
  if (s->kind == stream_record::role::control || s->kind == stream_record::role::encoder ||
      s->kind == stream_record::role::decoder)
    return critical_closed();
  // RFC 9204 2.2.2.2: a reset before the stream's end or its sections' decoding is cancelled
  // (abandon_reading, from drop_claimed or remove).
  if (s->claimed) {
    drop_claimed(*s);
    return;
  }
  // An unclaimed request has no response begun: its sending side ends with the reset too, or
  // QUIC never frees the stream (RFC 9114 4.1.1: H3_REQUEST_CANCELLED, the request dropped).
  if (s->kind == stream_record::role::request)
    (void)quic_->reset_stream(id, code(error_code::request_cancelled));
  remove(s);
}

void server_connection::shutdown() noexcept {
  if (goaway_sent_ || closed_ || !started_)
    return;
  goaway_sent_ = true;
  goaway_id_ = next_request_;
  std::byte out[max_frame_header_size + 8];
  const std::size_t n = write_integer_frame(out, frame_type::goaway, goaway_id_);
  if (!queue(control_, control_out_, {out, n}, false))
    fail(error_code::internal_error);
}

bool server_connection::answers_acknowledged() noexcept {
  if (!goaway_sent_ || closed_)
    return false;
  while (acknowledged_below_ < goaway_id_ && quic_->send_acknowledged(acknowledged_below_))
    acknowledged_below_ += 4; // the next client-initiated bidirectional stream
  return acknowledged_below_ >= goaway_id_ && control_out_.empty() && encoder_out_.empty() &&
         quic_->unacknowledged(control_) == 0 && quic_->unacknowledged(encoder_stream_) == 0;
}

bool server_connection::idle() const noexcept {
  if (closed_) // the QUIC connection is not touched again
    return false;
  for (const stream_record* s = streams_; s != nullptr; s = s->next)
    if (s->kind == stream_record::role::request)
      return false;
  return quic_->streams_acknowledged(quic::stream_kind::bidi);
}

} // namespace vtr::http3
