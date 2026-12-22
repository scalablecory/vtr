// Internal to http3's sources: the record a server_connection keeps per peer stream
// (connection.hpp), shared by src/connection.cpp, src/request.cpp and src/response.cpp.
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
  // trailers; `answered` once a response is queued (input is then discarded).
  enum class phase : std::uint8_t { headers, body, trailers_done, offered, answered };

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
  bool out_fin = false;
  bool fin_read = false;        // the stream's end has been read (or is in `held`)
  bool stopped = false;         // STOP_SENDING sent: the rest of the input is not wanted
  bool blocked = false;         // the section waits on the encoder stream
  bool section_skipped = false; // too large: read and dropped (431)
  bool section_unread = false;  // a section with dynamic references was not acknowledged
  bool head_request = false;    // :method HEAD
  bool has_content_length = false;
  std::uint64_t content_length = 0;
  http::request_head head{};
  std::byte* body = nullptr; // in `arena`
  std::size_t body_size = 0, body_capacity = 0;
  std::uint64_t data_received = 0; // DATA payload octets, kept or not
};

} // namespace vtr::http3
