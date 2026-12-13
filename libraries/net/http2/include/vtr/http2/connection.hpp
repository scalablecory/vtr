// The HTTP/2 connection state machine (RFC 9113), sans-I/O, for either role, over caller
// storage (decision 0048). No allocation; every limit is a config value or a storage size.
//
// Input: the caller feeds received bytes to receive(); it consumes whole frames (and, for a
// server, the client preface first) and returns at most one event per call, with what it
// consumed. DATA payloads and decoded fields in an event are borrowed: from the input
// (DATA) and from the connection's decode buffer (fields), valid until the next receive().
// receive() never needs more than max_frame_size + 9 bytes of input to make progress.
//
// Output: frames the protocol owes the peer (the initial SETTINGS, SETTINGS and PING
// acknowledgements, WINDOW_UPDATE, RST_STREAM, GOAWAY) are kept as bounded state and
// written by write_control(); the caller writes HEADERS and DATA with write_headers(),
// write_request() and write_data(), choosing streams with next_stream() (RFC 9218
// priorities). Every write either writes whole frames into `out` or nothing.
//
// Errors (RFC 9113 5.4): a connection error queues GOAWAY with its code and returns a
// connection_error event; afterwards the caller writes the control frames out and closes.
// A stream error queues RST_STREAM and returns a stream_error event naming the stream.
//
// Abuse limits (decision 0048), each counted in `stats` and ending the connection with
// ENHANCE_YOUR_CALM unless noted: field blocks over the block storage (COMPRESSION_ERROR)
// or over max_continuations frames; lists over max_header_list_size are decoded, dropped and
// reported (`too_large`); peer resets past reset_budget; owed PING and SETTINGS answers and
// RST_STREAM frames past their bounds; control frames past control_frame_budget without
// progress. Work per frame is linear in its length, plus the stream table for scheduling.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/http/parser.hpp>
#include <vtr/http2/frame.hpp>
#include <vtr/http2/hpack.hpp>
#include <vtr/http2/priority.hpp>

namespace vtr::http2 {

enum class role : std::uint8_t { server, client };

struct config {
  role side = role::server;
  // Advertised in our SETTINGS and enforced.
  std::uint32_t header_table_size = 4096; // our decoder's table (at most its storage)
  std::uint32_t initial_window_size = default_window;
  std::uint32_t max_frame_size = min_max_frame_size;
  std::uint32_t max_header_list_size = 16384; // also the decode buffer's field bytes
  // The connection-level receive window, opened with a WINDOW_UPDATE at the start.
  std::uint32_t connection_window = 1u << 20;
  // Abuse limits (decision 0048).
  std::uint32_t max_continuations = 32;      // CONTINUATION frames per field block
  std::uint32_t reset_budget = 200;          // peer resets of unfinished streams, earned back
  std::uint32_t control_frame_budget = 1000; // frames without progress
  std::uint32_t max_pending_pings = 4;
  std::uint32_t max_pending_settings_acks = 4;

  // Refuses settings outside RFC 9113 6.5.2's ranges (an initial window over 2^31 - 1, a
  // frame size outside 2^14 to 2^24 - 1), a connection window under the initial 65,535 or
  // over 2^31 - 1, a header list size of 0, and a budget of 0 for control frames, PINGs or
  // SETTINGS acknowledgements (the first would end any connection). A connection built
  // with an invalid config starts failed (counted in connection_errors) and writes nothing,
  // not even its SETTINGS.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return initial_window_size <= max_window && max_frame_size >= min_max_frame_size &&
           max_frame_size <= max_max_frame_size && connection_window >= default_window &&
           connection_window <= max_window && max_header_list_size > 0 &&
           control_frame_budget > 0 && max_pending_pings > 0 && max_pending_settings_acks > 0;
  }
};

struct stats {
  std::uint64_t frames_received = 0, streams_opened = 0, streams_refused = 0, resets_received = 0,
                resets_sent = 0, stream_errors = 0, connection_errors = 0,
                too_large_lists = 0, // field lists over max_header_list_size (431 or reset)
      oversized_blocks = 0,          // field blocks over the block storage
      continuation_floods = 0,       // more than max_continuations in a block
      rapid_resets = 0,              // reset_budget exhausted
      control_floods = 0,            // control_frame_budget exhausted
      ping_floods = 0, settings_floods = 0, reset_floods = 0, // owed answers past bounds
      ignored_frames = 0; // on streams we reset, or above our GOAWAY
};

enum class stream_state : std::uint8_t {
  idle_prioritized, // idle, with a PRIORITY_UPDATE buffered (RFC 9218 7.1)
  open,
  half_closed_local,  // we sent END_STREAM
  half_closed_remote, // the peer sent END_STREAM
};

// One entry of the stream table. Free when id == 0.
struct stream_slot {
  std::uint32_t id = 0;
  stream_state state = stream_state::open;
  bool headers_received = false; // the initial (final, for a client) field section
  bool has_content_length = false;
  bool want_end = false;      // set_pending: END_STREAM after the pending bytes
  bool response_done = false; // server: we sent END_STREAM (for the reset budget)
  bool head_request = false;  // client: a HEAD request (its response has no content)
  priority prio{};
  std::int64_t send_window = 0; // may go negative after a SETTINGS change (6.9.2)
  std::int64_t recv_window = 0;
  std::uint32_t recv_unacked = 0; // consumed and not yet returned by WINDOW_UPDATE
  std::uint64_t content_length = 0, data_received = 0;
  std::uint64_t pending = 0; // bytes the caller wants to send (scheduling)
  std::uint64_t served = 0;  // round-robin order among incremental streams
};

// The connection's storage, as spans (connection_storage below provides them).
struct storage_view {
  std::span<stream_slot> streams; // its size is SETTINGS_MAX_CONCURRENT_STREAMS
  std::span<char> decoder_table;  // at least config.header_table_size and 4096
  std::span<hpack::dynamic_table::slot> decoder_slots;
  std::span<char> encoder_table; // empty: our encoder uses no dynamic table
  std::span<hpack::dynamic_table::slot> encoder_slots;
  std::span<std::byte> block;    // one field block's fragments
  std::span<char> decoded;       // max_header_list_size + decoder table capacity
  std::span<http::field> fields; // fields of one decoded list
};

template <std::uint32_t MaxStreams = 100, std::uint32_t DecoderTable = 4096,
          std::uint32_t EncoderTable = 0, std::uint32_t MaxBlock = 16384,
          std::uint32_t MaxList = 16384, std::uint32_t MaxFields = 100>
struct connection_storage {
  static_assert(DecoderTable >= 4096, "the peer may use 4096 octets before our SETTINGS arrive");
  static constexpr std::uint32_t max_streams = MaxStreams;
  std::array<stream_slot, MaxStreams> streams{};
  std::array<char, DecoderTable> decoder_table;
  std::array<hpack::dynamic_table::slot, DecoderTable / 32> decoder_slots;
  std::array<char, EncoderTable> encoder_table;
  std::array<hpack::dynamic_table::slot, EncoderTable / 32> encoder_slots;
  std::array<std::byte, MaxBlock> block;
  std::array<char, MaxList + DecoderTable> decoded;
  std::array<http::field, MaxFields> fields;
  storage_view view() noexcept {
    return {streams,       decoder_table, decoder_slots, encoder_table,
            encoder_slots, block,         decoded,       fields};
  }
};

enum class event_kind : std::uint8_t {
  none,             // nothing complete in the input yet
  headers,          // a field section on `stream` (see event)
  data,             // DATA payload on `stream` (borrowed from the input)
  reset,            // the peer reset `stream` with `code`
  stream_error,     // we reset `stream` with `code` (RST_STREAM queued)
  goaway,           // the peer sent GOAWAY: streams above `last_stream` were not processed
  connection_error, // fatal: GOAWAY with `code` queued; write it out and close
};

struct event {
  event_kind kind = event_kind::none;
  std::uint32_t stream = 0;
  bool end_stream = false;
  error_code code = error_code::no_error;
  std::uint32_t last_stream = 0;
  std::span<const std::byte> data;
  // headers: the regular fields (Cookie crumbs joined, RFC 9113 8.2.3) and the pseudo
  // fields of a request (method, scheme, authority, path) or a response (status).
  std::span<const http::field> fields;
  std::string_view method, scheme, authority, path;
  std::uint16_t status = 0;
  bool trailers = false;  // a trailer section
  bool interim = false;   // client: a 1xx response
  bool too_large = false; // over max_header_list_size: no fields (a server answers 431)
};

struct receive_result {
  std::size_t consumed = 0;
  event ev;
};

enum class send_error : std::uint8_t {
  no_room,       // `out` is too small: nothing was written
  not_writable,  // the stream is not open for sending (or unknown)
  invalid_field, // a name that is not a lowercase-able token, or CR, LF, NUL in a value
  refused,       // client: the peer's stream limit, its GOAWAY, or stream IDs exhausted
  failed,        // the connection failed
};

// What write_headers sends: pseudo fields, then a prepared HPACK image (prepared.hpp; it may
// hold :status), then regular fields.
struct header_list {
  std::span<const http::field> pseudo;
  std::span<const std::byte> prepared;
  std::span<const http::field> fields;
};

struct data_written {
  std::size_t taken = 0;   // payload bytes taken from `data`
  std::size_t written = 0; // bytes written to `out`
  bool ended = false;      // END_STREAM was sent
};

class connection {
public:
  connection(const config& cfg, storage_view st, stats& s) noexcept;

  // --- input --------------------------------------------------------------------------
  receive_result receive(std::span<const std::byte> in) noexcept;
  // Returns `n` received DATA bytes of `stream` to the flow-control windows (WINDOW_UPDATE
  // when half of a window is used). Call once the bytes have been handled.
  void consume(std::uint32_t stream, std::size_t n) noexcept;

  // --- output -------------------------------------------------------------------------
  [[nodiscard]] bool wants_control() const noexcept;
  // Writes owed control frames, whole, as many as fit.
  std::size_t write_control(std::span<std::byte> out) noexcept;
  // Server: the response's field section (end_stream when there is no content).
  std::expected<std::size_t, send_error> write_headers(std::uint32_t stream, const header_list& h,
                                                       bool end_stream,
                                                       std::span<std::byte> out) noexcept;
  // Client: opens the next stream with this request's field section; its ID in `stream`.
  std::expected<std::size_t, send_error> write_request(const header_list& h, bool end_stream,
                                                       std::span<std::byte> out,
                                                       std::uint32_t& stream) noexcept;
  // DATA frames from `data`, within both send windows, the peer's frame size and `out`.
  // `end_stream` is sent with the last of `data` (an empty `data` sends it alone).
  data_written write_data(std::uint32_t stream, std::span<const std::byte> data, bool end_stream,
                          std::span<std::byte> out) noexcept;
  // Resets a stream (RST_STREAM queued). A server's NO_ERROR after a complete response
  // tells the client to stop sending its body (RFC 9113 8.1).
  void reset(std::uint32_t stream, error_code code) noexcept;
  // Sends GOAWAY: no stream above the last one received will be processed. With
  // no_error the open streams finish; with another code the connection fails.
  void shutdown(error_code code = error_code::no_error) noexcept;

  // --- scheduling (RFC 9218) ------------------------------------------------------------
  // Declares what the caller has to send on `stream` (bytes, and whether END_STREAM
  // follows them); next_stream() considers it.
  void set_pending(std::uint32_t stream, std::uint64_t bytes, bool end) noexcept;
  // The stream to send DATA on next: the most urgent; within one urgency the lowest
  // non-incremental ID and the incremental ones round robin, alternating between the two
  // kinds so neither starves. 0 when nothing can be sent (windows closed, nothing pending).
  [[nodiscard]] std::uint32_t next_stream() const noexcept;

  // --- state ----------------------------------------------------------------------------
  [[nodiscard]] bool failed() const noexcept { return failed_; }
  [[nodiscard]] bool going_away() const noexcept { return goaway_sent_ || failed_; }
  [[nodiscard]] bool peer_going_away() const noexcept { return peer_goaway_; }
  [[nodiscard]] std::uint32_t active_streams() const noexcept;
  [[nodiscard]] const stream_slot* find(std::uint32_t stream) const noexcept;
  [[nodiscard]] std::int64_t send_window(std::uint32_t stream) const noexcept;
  [[nodiscard]] std::int64_t connection_send_window() const noexcept { return conn_send_; }
  [[nodiscard]] std::uint32_t peer_max_frame_size() const noexcept { return peer_max_frame_; }
  [[nodiscard]] std::uint32_t peer_max_concurrent_streams() const noexcept {
    return peer_max_streams_;
  }
  [[nodiscard]] const config& settings() const noexcept { return *cfg_; }
  [[nodiscard]] const hpack::decoder& decoder() const noexcept { return dec_; }

  // An upper bound of the bytes write_headers needs for `h`.
  [[nodiscard]] std::size_t headers_bound(const header_list& h) const noexcept;

private:
  stream_slot* slot(std::uint32_t id) noexcept;
  stream_slot* new_slot(std::uint32_t id) noexcept;
  void close(stream_slot& s) noexcept;
  [[nodiscard]] bool peer_initiated(std::uint32_t id) const noexcept;
  [[nodiscard]] bool idle(std::uint32_t id) const noexcept;
  [[nodiscard]] bool recently_reset(std::uint32_t id) const noexcept;
  void remember_reset(std::uint32_t id) noexcept;
  event fail(error_code e) noexcept;
  event stream_fail(std::uint32_t id, error_code e) noexcept;
  bool queue_reset(std::uint32_t id, error_code e) noexcept;
  bool spend_control() noexcept;
  void progress() noexcept { control_left_ = cfg_->control_frame_budget; }

  event on_frame(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_data(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_headers(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_continuation(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_block() noexcept;
  event on_priority(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_rst_stream(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_settings(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_ping(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_goaway(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_window_update(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_priority_update(const frame_header& h, std::span<const std::byte> p) noexcept;
  event request_headers(stream_slot* s, std::uint32_t id, const hpack::decoded& d) noexcept;
  event response_headers(stream_slot& s, const hpack::decoded& d) noexcept;
  event trailer_headers(stream_slot& s, const hpack::decoded& d) noexcept;
  bool join_cookies(std::size_t& count) noexcept;
  void end_remote(stream_slot& s) noexcept;
  void end_local(stream_slot& s) noexcept;
  std::expected<std::size_t, send_error> encode_block(std::uint32_t stream, const header_list& h,
                                                      bool end_stream,
                                                      std::span<std::byte> out) noexcept;

  const config* cfg_;
  storage_view st_;
  stats* stats_;
  hpack::dynamic_table dec_table_, enc_table_;
  hpack::decoder dec_;
  hpack::encoder enc_;

  // Connection state.
  bool preface_done_ = false;      // server: the client preface was read
  bool settings_received_ = false; // the peer's first SETTINGS
  bool failed_ = false, goaway_sent_ = false, peer_goaway_ = false;
  bool peer_no_rfc7540_known_ = false, peer_no_rfc7540_ = false;
  std::uint32_t last_peer_stream_ = 0; // highest stream the peer opened
  std::uint32_t next_local_stream_;    // next stream we open (client: odd)
  std::uint32_t goaway_last_ = 0;      // in the GOAWAY we sent
  std::uint32_t peer_goaway_last_ = max_stream_id;
  std::int64_t conn_send_ = default_window;
  std::int64_t conn_recv_ = default_window;
  std::uint32_t conn_unacked_ = 0;
  std::uint32_t local_initial_window_ = default_window; // in effect (ours once acknowledged)
  std::uint32_t peer_initial_window_ = default_window;
  std::uint32_t peer_max_frame_ = min_max_frame_size;
  std::uint32_t peer_max_streams_ = 0xffffffff;
  std::uint32_t settings_unacked_ = 0; // our SETTINGS frames not yet acknowledged
  std::uint32_t reset_left_, control_left_;
  std::uint64_t served_counter_ = 0;
  std::uint8_t prefer_incremental_ = 0; // per urgency, alternation (bit per level)
  bool windows_owed_ = false;           // a stream's WINDOW_UPDATE is due

  // A field block in progress (HEADERS then CONTINUATION).
  bool in_block_ = false;
  std::uint32_t block_stream_ = 0, block_size_ = 0, continuations_ = 0;
  bool block_end_stream_ = false, block_self_dependent_ = false;

  // Owed control frames.
  bool settings_owed_ = true, conn_window_owed_ = false;
  std::uint32_t settings_acks_owed_ = 0;
  std::array<std::array<std::byte, 8>, 8> pings_{};
  std::uint32_t pings_owed_ = 0;
  static constexpr std::uint32_t max_resets_owed = 16;
  std::array<std::pair<std::uint32_t, error_code>, max_resets_owed> resets_{};
  std::uint32_t resets_owed_ = 0;
  bool goaway_owed_ = false;
  error_code goaway_code_ = error_code::no_error;
  // Streams we reset recently: their frames in flight are processed minimally (5.1).
  static constexpr std::uint32_t recent_resets = 32;
  std::array<std::uint32_t, recent_resets> recent_{};
  std::uint32_t recent_at_ = 0;
  // Streams that ended recently: a HEADERS on one is STREAM_CLOSED (5.1); on an ID never
  // used below the last, PROTOCOL_ERROR (5.1.1).
  std::array<std::uint32_t, recent_resets> closed_{};
  std::uint32_t closed_at_ = 0;
};

} // namespace vtr::http2
