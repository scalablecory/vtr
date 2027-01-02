// An HTTP/3 server connection (RFC 9114) over a borrowed quic::connection: sans-I/O, no
// executor, no timer (decision 0125 alternative A). The caller drives the QUIC connection
// and hands each of its events to on_quic_event; this turns them into requests, and
// writes the responses it is given straight into the QUIC streams, whose send rings and
// credit are the back-pressure (output that does not fit waits here, on the heap, until
// the stream is writable again).
//
// Streams (decision 0125 item 4): once the handshake completes it opens the control
// stream (SETTINGS first) and the QPACK encoder and decoder streams. Of the peer's
// unidirectional streams, a control, encoder and decoder stream each at most once (a second
// is H3_STREAM_CREATION_ERROR; closing one is H3_CLOSED_CRITICAL_STREAM), a push stream is
// H3_STREAM_CREATION_ERROR, and an unknown type is answered STOP_SENDING with
// H3_STREAM_CREATION_ERROR and read no further (6.2.3). Client-initiated bidirectional
// streams are requests.
//
// Frames (item 5; RFC 9114 7): the peer's control stream starts with SETTINGS
// (H3_MISSING_SETTINGS otherwise) and holds no second one, no DATA, HEADERS or
// PUSH_PROMISE (H3_FRAME_UNEXPECTED); GOAWAY's push ID never grows and MAX_PUSH_ID never
// shrinks (H3_ID_ERROR); push is not offered, so CANCEL_PUSH names a push never promised
// (H3_ID_ERROR, 7.2.3) and PUSH_PROMISE from a client is H3_FRAME_UNEXPECTED (7.2.5).
// HTTP/2's reserved frame types are H3_FRAME_UNEXPECTED anywhere; unknown types are
// skipped. A request stream is HEADERS, then DATA frames, then at most one trailing
// HEADERS; anything else, or a frame after the trailers, is H3_FRAME_UNEXPECTED. A
// one-integer frame whose payload is not exactly one integer, and a SETTINGS frame that
// ends inside a setting, are H3_FRAME_ERROR.
//
// Requests (item 7): a request's field section is gathered in its stream's heap block (at
// most four times our SETTINGS_MAX_FIELD_SECTION_SIZE: Huffman codes reach 30 bits per
// octet), decoded by QPACK (a section ahead of the table waits, counted against our
// SETTINGS_QPACK_BLOCKED_STREAMS; one past it is QPACK_DECOMPRESSION_FAILED), checked as
// RFC 9114 4.2 and 4.3.1 say (a failure is H3_MESSAGE_ERROR on the stream: RESET_STREAM
// and STOP_SENDING) and copied into the stream's alloc::arena as an http::request_head
// with version_major 3. A section whose decoded size passes our limit is answered 431,
// a body past config::max_body 413, and memory refused 503: each without the handler, the
// stream's remaining input then refused with STOP_SENDING (H3_NO_ERROR, 4.1.2). A
// Content-Length that disagrees with the DATA received is H3_MESSAGE_ERROR (4.1.2). The
// body is gathered into the arena (the buffered handler kind, decision 0125 item 8); a
// request is offered (poll) once its stream's end is read. A trailing HEADERS section is
// checked as a head's regular fields are (4.2; a pseudo-header field in it, 4.3, is
// H3_MESSAGE_ERROR), its decoded size held to the same limit (431), and its fields copied
// into the arena as the head's trailers (http::request_head::trailers()).
//
// Pulled bodies (config::offer_heads, the pulled handler kinds): a request is offered once
// its head is decoded, and its stream is read no further than read_body asks: QUIC
// extends the stream's credit only for what has been read, so a caller that stops reading
// holds the peer back (RFC 9000 4.1). read_body moves the DATA payloads into the caller's
// buffer; poll reports event_kind::body when more input came after a read found none.
// max_body is the caller's to enforce on a pulled body. The head says how the body is
// framed: length (content-length), none (the stream ended with the head) or chunked
// (until the stream's end). Trailers are kept as a gathered body's are (below); ones
// too large or refused memory reset the stream (H3_EXCESSIVE_LOAD, H3_INTERNAL_ERROR). A
// request answered or released before its body ended is refused the rest with
// STOP_SENDING (H3_NO_ERROR, 4.1.2). gather() turns an offered request back to gathering:
// it is offered again at its stream's end, its body whole (max_body: 413).
//
// Errors are values throughout (decision 0096 item 4.3: a peer sends them at line rate):
// a connection error closes the QUIC connection with its code (close_code() says which);
// a stream error resets the stream. Nothing here throws, and every function is noexcept.
//
// Memory (item 10): the QPACK tables, stream records, queued output and gathered sections
// come from the heap of the alloc::arena_memory given (its take and give), each request's
// head and body from an arena over it; nothing is fixed in count. The tables are taken
// when the handshake completes; refused, the connection closes with H3_INTERNAL_ERROR. A
// refused stream record rejects its request (H3_REQUEST_REJECTED); a response's buffers
// are all taken before QPACK's encoder changes its table, so their refusal fails that
// stream alone.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/id_tree.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http3/detail/bytes.hpp>
#include <vtr/http3/frame.hpp>
#include <vtr/io/write_mode.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/varint.hpp>
#include <vtr/time/time.hpp>

namespace vtr::http3 {

namespace detail {
// The lists of its connection that a request's record is in: of those to poll, of those whose
// field section waits on the encoder stream, and of those with a deadline.
struct ready_hook : list_hook {};
struct waiting_hook : list_hook {};
struct timed_hook : list_hook {};
} // namespace detail

// What the server advertises and enforces. Run-time values (decision 0124): no field has
// a compile-time ceiling.
struct config {
  // SETTINGS_MAX_FIELD_SECTION_SIZE: a request's decoded field section past it is 431.
  std::uint64_t max_field_section_size = 16384;
  // SETTINGS_QPACK_MAX_TABLE_CAPACITY: our decoder's table, in octets (0: no table).
  std::uint64_t qpack_max_table_capacity = 4096;
  // SETTINGS_QPACK_BLOCKED_STREAMS: request streams that may wait on the encoder stream.
  std::uint64_t qpack_blocked_streams = 16;
  // Our encoder's table, at most (the peer's capacity bounds it too).
  std::uint64_t encoder_table_capacity = 4096;
  // Our encoder's unacknowledged sections; past them it writes static references and
  // literals only.
  std::size_t encoder_sections = 32;
  // Our decoder stream's instructions (acknowledgments, cancellations) held while QUIC has
  // no flow credit for them, in octets: past it the peer, which gives the stream no credit
  // while it makes more of them, is H3_EXCESSIVE_LOAD (RFC 9204 7.3; RFC 9114 10.5).
  std::size_t decoder_backlog = 4096;
  // A request body gathered for the handler, in octets: past it the answer is 413.
  std::uint64_t max_body = 1u << 20;
  // Offers each request once its head is decoded instead of at its stream's end: its body
  // is then read by read_body as the caller asks (the header comment's "Pulled bodies"),
  // or gathered after all once the caller calls gather().
  bool offer_heads = false;

  // False for a value no SETTINGS frame can carry (past QUIC's 62-bit integers), a field
  // section limit of 0 or one whose four-fold gathering bound overflows, a table whose
  // heap block's size overflows std::size_t, or a decoder backlog shorter than one
  // instruction. server_connection's constructor requires it.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const std::uint64_t table_limit =
        std::min<std::uint64_t>(quic::max_varint, ~std::size_t{0} / 8);
    return max_field_section_size != 0 && max_field_section_size <= quic::max_varint / 4 &&
           qpack_max_table_capacity <= table_limit && encoder_table_capacity <= table_limit &&
           qpack_blocked_streams <= quic::max_varint &&
           encoder_sections <= ~std::size_t{0} / sizeof(qpack::section_record) / 8 &&
           decoder_backlog >= qpack::decoder::max_instruction_size;
  }
};

// What on_quic_event and poll report.
enum class event_kind : std::uint8_t {
  none,
  request, // `stream`'s request is whole: request_head(), request_body(); then respond()
  closed,  // the connection is closed (close_code(), or the QUIC connection's reason)
  // The peer reset `stream`, or asked us to stop sending on it, while its request was
  // offered and not yet released: its response can no longer go; release() it.
  reset,
  // A pulled body's stream has input (or its end) for read_body, after a read found none.
  body,
  // expire_stalled reset `stream` while its request was offered and not yet released: its
  // response can no longer go; release() it.
  stalled,
};

// One event.
struct event {
  event_kind kind = event_kind::none;
  quic::stream_id stream = 0;
};

// What one read_body call gave: `size` octets of the body; `ended` once its end has been
// read and checked; `failed` when it never will (a stream or connection error, the peer's
// reset, a request no longer offered). Neither and no octets: nothing yet (event_kind::body
// says when to read again).
struct body_piece {
  std::size_t size = 0;
  bool ended = false;
  bool failed = false;
};

// What one expire_stalled call did: the responses it reset, and the earliest deadline
// still running (time::instant::max(): none).
struct stall_sweep {
  std::size_t expired = 0;
  time::instant next = time::instant::max();
};

// How long a request may take to arrive (expire_arriving): `head` from its stream's first octet
// to the end of its fields, and `body` from there to the stream's end.
struct arrival_limits {
  time::duration head = time::seconds(10);
  time::duration body = time::seconds(30);
};
// What one expire_arriving call did: the requests it answered 408, and the earliest deadline
// still running (time::instant::max(): none).
struct late_sweep {
  std::size_t expired = 0;
  time::instant next = time::instant::max();
};

// What the connection did; written only by its own calls.
struct stats {
  std::uint64_t requests = 0;        // requests offered to the caller
  std::uint64_t responses = 0;       // respond() calls taken
  std::uint64_t answered_here = 0;   // 413, 431 and 503 answers made without the caller
  std::uint64_t stream_errors = 0;   // request streams reset with a stream error
  std::uint64_t blocked = 0;         // field sections that waited on the encoder stream
  std::uint64_t skipped_frames = 0;  // frames of unknown types
  std::uint64_t refused_streams = 0; // unknown unidirectional streams refused
  std::uint64_t memory_refusals = 0; // heap or arena refusals
  // Response sections past the peer's SETTINGS_MAX_FIELD_SECTION_SIZE, not sent (RFC 9114
  // 4.2.2): the call that made one fails as a refused heap's does.
  std::uint64_t oversized_sections = 0;
};

// The server side of HTTP/3 on one QUIC connection: streams, frames and QPACK as the
// header comment says; requests out through poll(), responses in through respond().
class server_connection {
public:
  // `quic` is the server side of one QUIC connection (it must outlive this, as must
  // `memory`). Call before its handshake completes, or at once after. Panics unless
  // `cfg.valid()`.
  server_connection(quic::connection& quic, alloc::arena_memory& memory,
                    const config& cfg = {}) noexcept;
  server_connection(const server_connection&) = delete;
  server_connection& operator=(const server_connection&) = delete;
  ~server_connection();

  // Hands one of the QUIC connection's events on (poll_event's, in order).
  void on_quic_event(const quic::event& happened) noexcept;
  // The next request or close, oldest first; false when there is none.
  bool poll(event& out) noexcept;

  // The request `poll` offered on `stream`: its head (version_major 3, fields in the
  // stream's arena) and body. Valid until respond(), release() or abandon() for the
  // stream (a response in steps leaves them valid until release()): a peer's reset does
  // not end them (event_kind::reset says it came). nullptr / empty when `stream` has no
  // request offered and unreleased.
  [[nodiscard]] const http::request_head* request_head(quic::stream_id stream) const noexcept;
  [[nodiscard]] std::span<const std::byte> request_body(quic::stream_id stream) const noexcept;
  // The stream's arena, which holds the head and body (for the handler's allocations).
  [[nodiscard]] alloc::arena* request_arena(quic::stream_id stream) noexcept;

  // Pulled bodies (the header comment; config::offer_heads). Whether the request offered
  // on `stream` was offered at its head, its body to read with read_body.
  [[nodiscard]] bool body_pulled(quic::stream_id stream) const noexcept;
  // Reads the next octets of the pulled body of the request offered on `stream` into `out`
  // (not empty), as many as have arrived and fit: the DATA payloads, frames removed. The
  // octets read from QUIC are those `out` holds at most, so the stream's credit grows by
  // what the caller takes. Valid for a claimed request until its release, whether its
  // response has gone or not; anything else is `failed`.
  body_piece read_body(quic::stream_id stream, std::span<std::byte> out) noexcept;
  // Gathers the body of the pulled request offered on `stream` after all, as offer_heads
  // false would: the request is no longer the caller's (nothing to release), and is
  // offered again (poll) once its stream has ended, its body whole. Nothing for a request
  // not pulled or whose body read_body has begun.
  void gather(quic::stream_id stream) noexcept;

  // Answers the request on `stream`: `status` (a final one, 200 to 599: any other, a 1xx included,
  // is a contract violation and panics), the fields (lowercase names; connection-specific fields
  // are dropped), and the body as one DATA frame, then the stream's end. A HEAD request's body is
  // not sent; 204 and 304 send none. The bytes are copied: the arguments may go when this returns.
  // False when the stream has no request to answer, or the response could not be encoded (the
  // stream is then reset with H3_INTERNAL_ERROR). The request is then released (release()).
  bool respond(quic::stream_id stream, std::uint16_t status, std::span<const http::field> fields,
               std::span<const std::byte> body) noexcept;

  // A response in steps (the streaming kinds, decision 0125 item 8): its HEADERS, then
  // DATA in pieces. Field names are sent lowercased (RFC 9114 4.2), as respond's.
  //
  // respond_head queues the HEADERS frame: `status` (200 to 599, as respond's: interim
  // responses are not offered), `fields`, and content-length when `content_length` is not
  // unknown_length (never for 204 and 304). `end` ends the stream after it; so does a
  // response without content (HEAD, 204, 304). False, with
  // nothing changed (QPACK's table, the stream and its queue as they were), when the
  // stream has no offered request whose head is unsent, the connection is closed, the
  // peer reset the stream, or the heap refused: the caller may then answer otherwise
  // (respond) or abandon.
  // `level` is QUIC's for it and for what its queue still holds later (quic::connection::write);
  // with io::more the caller says when it waits no longer: send_now, or the response's end.
  static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
  bool respond_head(quic::stream_id stream, std::uint16_t status,
                    std::span<const http::field> fields,
                    std::uint64_t content_length = unknown_length, bool end = false,
                    io::write_level level = io::flush) noexcept;
  // Queues `body` as one DATA frame (none when it is empty) and, with `end`, the stream's
  // end. The bytes are copied. False, with nothing changed, when the head has not gone, the
  // stream has ended (a response without content ends with its head: response_ended says
  // so, and its body is the caller's to drop), the connection is closed, the peer reset the
  // stream, or the heap refused. `level` as respond_head's.
  bool respond_data(quic::stream_id stream, std::span<const std::byte> body, bool end,
                    io::write_level level = io::flush) noexcept;
  // What the response has queued, and all else that QUIC holds back for more, goes now.
  void send_now(quic::stream_id stream) noexcept;
  // Whether QUIC was given octets with io::more since the last call.
  [[nodiscard]] bool took_more() noexcept { return std::exchange(took_more_, false); }
  // Ends the response with a trailer section (RFC 9114 4.1): `trailers` as one HEADERS
  // frame after the DATA, then the stream's end. Names are sent lowercased; pseudo-header,
  // connection-specific and framing fields are dropped, as respond's are. None (an empty
  // span): only the end, as respond_data({}, true). False, with nothing changed, as
  // respond_data (a response without content ended with its head, so it is refused too).
  bool respond_trailers(quic::stream_id stream, std::span<const http::field> trailers) noexcept;
  // Response octets queued on `stream` that QUIC has not taken yet (the steps' back-
  // pressure: a writer waits while it is past its bound). 0 for an unknown stream.
  [[nodiscard]] std::size_t pending_output(quic::stream_id stream) const noexcept;
  // Whether `stream`'s response is whole (its end queued: a head without content ends it)
  // and the peer has not reset it.
  [[nodiscard]] bool response_ended(quic::stream_id stream) const noexcept;
  // Whether what `stream`'s response has not sent yet never will be: the peer reset or stopped the
  // stream, an error in its input or reset() did, or the connection is closed.
  [[nodiscard]] bool response_lost(quic::stream_id stream) const noexcept;
  // Octets of the QPACK encoder stream that no packet has had yet and that the peer needs to read
  // `stream`'s head or trailers; with `acknowledged`, those that it has not acknowledged.
  [[nodiscard]] std::uint64_t inserts_owed(quic::stream_id stream,
                                           bool acknowledged) const noexcept;
  // The caller is done with the request (its head, body and arena go): a response that
  // has ended goes on leaving; one that has not is reset (H3_REQUEST_CANCELLED).
  void release(quic::stream_id stream) noexcept;
  // Gives up on the request: the stream is reset with H3_REQUEST_CANCELLED (`code`), and
  // the request released.
  void abandon(quic::stream_id stream, error_code code = error_code::request_cancelled) noexcept;
  // Cuts a claimed request's response short: the stream is reset with `code` and its
  // queued output dropped, the request kept (head and arena) until release(); further
  // steps are refused. A request not claimed is abandoned.
  void reset(quic::stream_id stream, error_code code) noexcept;

  // The stall deadline (sans-I/O: the caller passes the time and calls again by the
  // deadline returned). A request's response with octets queued here that QUIC has not
  // taken (the peer's credit closed, or its acknowledgments stopped) gets `limit` from the
  // call that first sees it so; each octet QUIC takes restarts it, so a response of any
  // length that keeps moving is never cut. Past it the stream is reset
  // (H3_REQUEST_CANCELLED, and STOP_SENDING if its input is not all read) and its queue
  // dropped: an unclaimed request goes at once, a claimed one is kept until release()
  // (poll reports event_kind::stalled). What QUIC has taken and the peer has not acknowledged
  // (quic::connection::unacknowledged: unsent for want of credit, in flight or lost) waits
  // too, and each octet acknowledged restarts the deadline as well: from the first call on,
  // an answered request's record is kept until the peer has acknowledged all of it, so what
  // QUIC's own stream buffer holds of a response is timed with the rest. `limit` is the same in
  // each call. A call costs what has moved since the last one and what is late, not what is open.
  stall_sweep expire_stalled(time::instant now, time::duration limit) noexcept;
  // The time for requests to arrive, asked in the same way: after each input, and by the deadline
  // returned. A request that is late is answered 408 without content and read no further; the
  // others on the connection go on. A pulled body is not timed here but for the head before it:
  // whoever reads it knows how long to wait. Beside expire_stalled, which is asked first, a body's
  // time begins when the client has acknowledged the 100 (Continue) that it asked for. `limits` are
  // the same in each call, and a call costs as little as expire_stalled's.
  late_sweep expire_arriving(time::instant now, const arrival_limits& limits) noexcept;

  // Sends GOAWAY: requests on streams the peer opens afterwards are rejected
  // (H3_REQUEST_REJECTED); those already open are served.
  void shutdown() noexcept;
  // After shutdown(): whether every request the GOAWAY let in is answered and the peer has
  // acknowledged all of it (RFC 9114 5.2): each request stream below the GOAWAY's ID has its
  // sending part acknowledged (quic::connection::send_acknowledged: its response and FIN,
  // or its reset), and so has every octet of the control stream (the GOAWAY) and of the
  // QPACK encoder stream (what the responses' sections may reference). The connection may
  // then be closed (H3_NO_ERROR) without dropping an answer the peer has not received.
  // False before shutdown() and once closed. Not const: it remembers how far it has found
  // the request streams acknowledged, so each stream is asked about until it is.
  [[nodiscard]] bool answers_acknowledged() noexcept;
  // Whether no request uses the connection: none is open (its stream has a record: being
  // read, offered, answered or its answer queued here), and the peer has acknowledged
  // everything written on every request stream (quic::connection::streams_acknowledged), so
  // a response in QUIC's stream buffer is still a use. Our control and QPACK streams are not
  // asked about: a peer that withholds their credit does not keep the connection from being
  // idle. False once closed. For a bound on a connection no request uses (the server's
  // idle_timeout).
  [[nodiscard]] bool idle() const noexcept;

  // The H3 or QPACK code the connection was closed with; no_error while it is open.
  [[nodiscard]] error_code close_code() const noexcept { return close_; }
  [[nodiscard]] bool closed() const noexcept { return closed_; }
  // The peer's SETTINGS (defaults until they arrive).
  [[nodiscard]] const settings& peer_settings() const noexcept { return peer_; }
  [[nodiscard]] bool peer_settings_received() const noexcept { return have_peer_settings_; }
  [[nodiscard]] const http3::stats& statistics() const noexcept { return stats_; }
  [[nodiscard]] const qpack::decoder& qpack_decoder() const noexcept { return decoder_; }
  [[nodiscard]] const qpack::encoder& qpack_encoder() const noexcept { return encoder_; }

private:
  struct stream_record;
  enum class critical : std::uint8_t { control, encoder, decoder };

  // Connection setup and the streams (src/connection.cpp).
  void start() noexcept;
  stream_record* find(quic::stream_id id) const noexcept;
  stream_record* add(quic::stream_id id) noexcept; // of a request, or a uni stream with no type yet
  // Drops a record: the rest of its input refused and a request's reading abandoned first
  // (refuse_rest, abandon_reading), then freed.
  void remove(stream_record* s) noexcept;
  // STOP_SENDING, once, for a stream whose end was not read. What had arrived is dropped, else
  // QUIC keeps the stream for who reads it, and the client can open one less for good.
  void refuse_rest(stream_record& s, error_code e) noexcept;
  // Frees a record, touching neither QUIC nor the decoder stream (the destructor's).
  void free_record(stream_record* s) noexcept;
  // RFC 9204 2.2.2.2: a request stream whose input is no longer read: a record dropped (remove:
  // released, swept, retired, reset, answered here, stopped), one kept for its caller though gone
  // (drop_claimed, a claimed stream error, reset), or one the peer stopped while it still arrives
  // (the STOP_SENDING event): a section waiting on the encoder stream is dropped (`blocked`
  // cleared), and when something may be left undecoded (a section, or input not read to its end)
  // one Stream Cancellation is written, so the peer's encoder unpins what the stream's sections
  // reference. Not with a table capacity of 0 (4.4.2 lets such a decoder omit it), nor once the
  // connection is closed. Once per stream.
  void abandon_reading(stream_record& s) noexcept;
  void fail(error_code e) noexcept;
  void on_readable(stream_record& s) noexcept;
  void read_uni(stream_record& s) noexcept;
  bool uni_type(stream_record& s, std::span<const std::byte>& in) noexcept;
  void control_bytes(std::span<const std::byte> in) noexcept;
  void control_frame_end(std::uint64_t type) noexcept;
  void settings_bytes(std::span<const std::byte> payload, bool last) noexcept;
  void encoder_bytes(std::span<const std::byte> in) noexcept;
  void decoder_bytes(std::span<const std::byte> in) noexcept;
  void on_peer_reset(quic::stream_id id) noexcept;
  void critical_closed() noexcept;
  // Output: our three streams and the request streams (src/response.cpp).
  // `queue` and `flush` give QUIC the level; io::more counts for took_more.
  std::expected<std::size_t, quic::stream_error>
  to_quic(quic::stream_id id, std::span<const std::byte> bytes, io::write_mode mode) noexcept;
  bool queue(quic::stream_id id, detail::byte_queue& q, std::span<const std::byte> bytes,
             io::write_level level = io::flush) noexcept;
  // Gives QUIC what it takes of `q` now: how much that was.
  std::size_t flush(quic::stream_id id, detail::byte_queue& q, io::write_mode mode) noexcept;
  // flush() of a request's response queue; what QUIC took begins the stall deadline again.
  void flush_out(stream_record& s) noexcept;
  void on_writable(quic::stream_id id) noexcept;
  void maybe_retire(stream_record& s) noexcept;
  void write_decoder_stream(std::span<const std::byte> bytes) noexcept;
  bool answer_here(stream_record& s, std::uint16_t status) noexcept;
  // Queues a HEADERS frame on `s`, with `after` more octets of the stream's queue reserved
  // behind it; false (nothing changed) when the heap refused, or the connection failed.
  // Status 0: a trailer section (no :status, no content-length).
  bool encode_head(stream_record& s, std::uint16_t status, std::span<const http::field> fields,
                   std::uint64_t content_length, std::size_t after) noexcept;
  bool encode_response(stream_record& s, std::uint16_t status, std::span<const http::field> fields,
                       std::span<const std::byte> body, bool head_only) noexcept;
  void stream_error(stream_record& s, error_code e) noexcept;
  // Request streams (src/request.cpp). Those returning bool return false when the record
  // is gone (a stream error) or the connection failed.
  enum class head_result : std::uint8_t { ok, malformed, no_memory };
  void read_request(stream_record& s) noexcept;
  bool hold(stream_record& s, std::span<const std::byte> in) noexcept;
  bool request_frames(stream_record& s, std::span<const std::byte> in) noexcept;
  bool headers_payload(stream_record& s, std::span<const std::byte> payload, bool last) noexcept;
  bool decode_section(stream_record& s) noexcept;
  void retry_blocked() noexcept;
  head_result build_head(stream_record& s, std::span<const qpack::field_line> lines,
                         std::span<http::field> fields) noexcept;
  bool keep_trailers(stream_record& s, std::span<const qpack::field_line> lines,
                     std::span<http::field> fields) noexcept;
  bool data_payload(stream_record& s, std::span<const std::byte> payload) noexcept;
  void request_end(stream_record& s) noexcept;
  void offer(stream_record& s) noexcept;
  void list_ready(stream_record& s) noexcept;
  void drop_claimed(stream_record& s) noexcept;
  void note_body(stream_record& s) noexcept;
  bool pull(stream_record& s, std::span<std::byte> room, std::size_t& out_size,
            bool& out_drained) noexcept;
  // The deadlines (src/deadlines.cpp). The list that a record is in says what its deadline is
  // for, and each list with deadlines has the earliest first: a deadline that is set goes to the
  // back, since its limit is the same for all. So a sweep looks at those that something happened
  // to since the last one, and at those that are due.
  enum class timing : std::uint8_t {
    arriving, // a request whose head or body comes next; the sweep sets its deadline
    head,     // its head has to arrive
    body,     // its body has to
    moved,    // QUIC or the peer took some of its response; the sweep sets its deadline
    unmoved,  // neither has since
    untimed   // in none of the lists
  };
  void put(stream_record& s, timing list) noexcept;
  void arrives(stream_record& s) noexcept; // unless the client still owes us an acknowledgment
  void moved(stream_record& s) noexcept;   // nothing until the first expire_stalled
  void unblock(stream_record& s) noexcept;

  quic::connection* quic_;
  alloc::arena_memory* memory_;
  config cfg_;
  // QPACK: our decoder (the peer's encoder stream), our encoder (the peer's decoder
  // stream), over tables and spans taken from the heap at start().
  qpack::dynamic_table decoder_table_{{}, {}}, encoder_table_{{}, {}};
  qpack::decoder decoder_;
  qpack::encoder encoder_;
  void* tables_ = nullptr; // the heap block the tables and spans live in
  std::size_t tables_size_ = 0;
  // Our streams, opened by start(); their output waiting for room.
  quic::stream_id control_ = 0, encoder_stream_ = 0, decoder_stream_ = 0;
  detail::byte_queue control_out_, encoder_out_, decoder_out_;
  std::uint64_t encoder_written_ = 0; // octets ever queued on the encoder stream (queue())
  bool started_ = false;
  bool took_more_ = false; // took_more
  // The peer's streams: which critical ones have been opened; the peer's control state.
  bool peer_critical_[3] = {};
  bool have_peer_settings_ = false;
  settings peer_{};
  std::uint32_t peer_seen_ = 0;        // settings ids applied (apply_setting's bits)
  frame_reader control_frames_;        // the peer's control stream
  std::byte control_payload_[24] = {}; // a control frame's payload gathered (or a setting)
  std::uint8_t control_have_ = 0;      // octets of it
  std::uint64_t peer_goaway_ = ~std::uint64_t{0}; // the push ID of the last GOAWAY
  std::uint64_t max_push_id_ = 0;
  bool have_max_push_id_ = false;
  detail::byte_queue encoder_in_; // a partial encoder instruction, held
  detail::byte_queue decoder_in_; // a partial decoder instruction, held
  // Every peer stream with a record: requests, and uni streams before and after their type.
  id_tree<stream_record, quic::stream_id, 2> streams_;
  std::size_t requests_ = 0; // those of them that are requests
  std::size_t blocked_ = 0;  // requests whose section waits on the encoder stream: in waiting_
  intrusive_list<stream_record, detail::waiting_hook> waiting_;
  // Requests to offer, in the order their ends were read.
  intrusive_list<stream_record, detail::ready_hook> ready_;
  std::array<intrusive_list<stream_record, detail::timed_hook>, 5> timed_; // by `timing`
  bool closed_ = false, close_reported_ = false;
  error_code close_ = error_code::no_error;
  bool goaway_sent_ = false;
  quic::stream_id goaway_id_ = 0;    // requests from here on are rejected
  quic::stream_id next_request_ = 0; // one past the largest request stream seen
  // answers_acknowledged: every request stream below it has its sending part acknowledged.
  quic::stream_id acknowledged_below_ = 0;
  // expire_stalled has been called: answered records wait for the peer's acknowledgment
  // (maybe_retire), so the stall deadline sees what QUIC holds.
  bool stall_watched_ = false;
  http3::stats stats_{};
};

} // namespace vtr::http3
