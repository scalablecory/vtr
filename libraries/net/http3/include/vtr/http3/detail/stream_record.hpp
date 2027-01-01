// Internal to http3's sources: the record a server_connection keeps per peer stream
// (connection.hpp), shared by src/connection.cpp, src/request.cpp, src/arriving.cpp and
// src/response.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/http3/connection.hpp>

namespace vtr::http3 {

struct server_connection::stream_record {
  // What the stream is: a unidirectional stream before its type is read, one of the
  // peer's critical streams, a request, or a stream read no further.
  enum class role : std::uint8_t { uni_untyped, control, encoder, decoder, request, ignored };
  // Where a request stream is (RFC 9114 4.1): before its HEADERS, in its body, after its
  // trailers; `responding` once a response's head is queued and its end is not;
  // `answered` once a whole response is queued (input is then discarded), or can no longer
  // go.
  enum class phase : std::uint8_t { headers, body, trailers_done, offered, responding, answered };

  stream_record(quic::stream_id stream, alloc::arena_memory& memory) noexcept
      : id(stream), arena(memory), section(memory), held(memory), out(memory) {}

  quic::stream_id id;
  stream_record* next = nullptr;  // the connection's list of records
  stream_record* ready = nullptr; // the connection's list of requests to offer
  role kind = role::request;
  phase at = phase::headers;
  // A uni stream's type, read as it arrives (a variable-length integer).
  std::array<std::byte, 8> type_bytes{};
  std::uint8_t type_have = 0;
  frame_reader frames;
  // The request: head and body in `arena`; the HEADERS payload gathered in `section`
  // (kept while blocked) and the input read after it in `held`, until the section
  // decodes; response bytes waiting for room in `out`, the end after them.
  alloc::arena arena;
  detail::byte_queue section;
  detail::byte_queue held;
  detail::byte_queue out;
  // How far the encoder stream has to arrive for the response's sections to be read
  // (encoder_written_ then; 0: they refer to nothing the peer had not acknowledged).
  std::uint64_t inserts_end = 0;
  bool out_fin = false;
  bool more = false;            // what is in `out` was written with io::more
  bool fin_read = false;        // the stream's end has been read (or is in `held`)
  bool stopped = false;         // STOP_SENDING sent: the rest of the input is not wanted
  bool blocked = false;         // the section waits on the encoder stream
  bool section_skipped = false; // too large: read and dropped (431)
  bool section_unread = false;  // a section with dynamic references was not acknowledged
  // abandon_reading ran: the input is not wanted, its Stream Cancellation (if owed) sent.
  bool reading_abandoned = false;
  bool head_request = false; // :method HEAD
  // poll() offered the request and the caller has not released it: the record (its head
  // and arena) stays, whatever the peer does, until release(), respond() or abandon().
  bool claimed = false;
  // The peer reset the stream or stopped our sending while claimed: its response is dropped
  // (our side reset), and poll() reports it (event_kind::reset) once.
  bool gone = false;
  // expire_stalled reset it (with `gone`): poll reports event_kind::stalled, not reset.
  bool stalled = false;
  bool no_content = false; // respond_head's response carries no content (DATA dropped)
  // The stall deadline (expire_stalled): octets of `out` QUIC has taken (flush_out), their
  // count and QUIC's unacknowledged octets of the stream when the deadline last started,
  // and the deadline ({}: none running).
  // The third has another use while no deadline runs and there is no response: until when the part
  // of the request that `timed` names has to arrive (expire_arriving).
  std::uint64_t out_taken = 0, stall_mark = 0;
  union {
    std::uint64_t stall_unacked = 0;
    time::instant arrives_until;
  };
  time::instant stall_until{};
  bool has_content_length = false;
  std::uint64_t content_length = 0;
  http::request_head head{};
  std::byte* body = nullptr; // in `arena`
  std::size_t body_size = 0, body_capacity = 0;
  std::uint64_t data_received = 0; // DATA payload octets, kept or not
  // While `blocked`: the section's Required Insert Count, which the decoder's insert count
  // must reach before the section is decoded again (retry_blocked).
  std::uint64_t required_inserts = 0;
  // A pulled body (config::offer_heads): `pulled` from its head's decoding until gather();
  // `at` then says where the response is, and these where the input is. `held` keeps the
  // input read with the head, the reader's to take. Set by read_body: `pull_begun` at its
  // first call, `pull_out` and `pull_have` while it runs (where the DATA payloads go, and
  // how many have), `pull_left` (the input a blocked section left untaken), and
  // `body_ended` once the end is read and checked. `trailers_read` once the trailing
  // HEADERS decoded; `body_ready` from the input's note (poll's event_kind::body) until
  // read_body runs; `regathered` once gather() turned it back (offered again, not counted).
  bool pulled = false;
  bool pull_begun = false;
  bool body_ended = false;
  bool trailers_read = false;
  bool body_ready = false;
  bool regathered = false;
  // Two octets: the constructor then clears it and the six flags in one store.
  enum class arriving : std::uint16_t { untimed, head, body };
  arriving timed = arriving::untimed;
  std::byte* pull_out = nullptr;
  std::size_t pull_have = 0, pull_left = 0;

  // Where the input is (phase::headers, body or trailers_done).
  [[nodiscard]] phase input_phase() const noexcept {
    if (!pulled)
      return at;
    return trailers_read ? phase::trailers_done : phase::body;
  }
  // Whether the request may still be answered (respond, respond_head): offered whole, or
  // pulled and claimed with no response begun.
  [[nodiscard]] bool unanswered() const noexcept {
    return at == phase::offered ||
           (pulled && claimed && (at == phase::body || at == phase::trailers_done));
  }
};

} // namespace vtr::http3
