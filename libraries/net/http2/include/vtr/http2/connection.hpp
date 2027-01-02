// The HTTP/2 connection state machine (RFC 9113), sans-I/O, for either role (decision 0048).
// Every limit is a config value, and streams have none unless one is configured.
//
// Memory: a connection that has no stream holds this object and its tables of HPACK, no more.
// Each open stream has a record of its own (some 160 octets), from its HEADERS to its end, and
// each that we reset a smaller one until the peer must have read of it. A field block that comes
// in several frames has room from its first to its last, and a decoded list from its block's end
// until release_fields() or the connection's end. All of it is taken from `memory` when it is
// needed, by default from the pool that all connections of a core share (alloc::default_take),
// which gives back to one what another has just given back.
//
// Input: the caller feeds received bytes to receive(); it consumes whole frames (and, for a
// server, the client preface first) and returns at most one event per call, with what it
// consumed. DATA payloads and decoded fields in an event are borrowed: from the input
// (DATA) and from the decoded list's room (fields), valid until the next receive() or
// release_fields().
// A caller whose buffer holds max_frame_size + 9 octets always has a whole frame to give.
// One with a smaller buffer (at least min_full_input) says when it is full (`in_full`):
// a frame longer than the input is then taken in pieces as its octets arrive, its header
// checked first. DATA's payload comes as several data events (END_STREAM with the last; the
// windows and Content-Length are charged for the whole frame at its start), a field block
// fragment is copied into the block's room, SETTINGS is applied entry by entry (its
// acknowledgement owed after the last), GOAWAY's debug data and an unknown type's payload
// are dropped, and a PRIORITY_UPDATE whose value is longer than the input is ignored once
// its stream is checked (a priority signal is a hint: RFC 9218 2). PING, RST_STREAM,
// WINDOW_UPDATE and PRIORITY are never that long: their length is a FRAME_SIZE_ERROR.
//
// Output: frames the protocol owes the peer (the initial SETTINGS, SETTINGS and PING
// acknowledgements, WINDOW_UPDATE, RST_STREAM, GOAWAY) are kept as bounded state and
// written by write_control(); the caller writes HEADERS and DATA with write_headers(),
// write_request() and write_data(), choosing streams with next_stream() (RFC 9218
// priorities). Every write either writes whole frames into `out` or nothing.
//
// Owed answers and reading: when the PING or SETTINGS acknowledgements owed, or the
// RST_STREAM frames owed, reach their bound (max_pending_pings, max_pending_settings_acks,
// resets_owed_bound), receive() stops before the next frame and says so
// (`control_due`). A caller that then writes them (write_control(), flushing when `out` is
// full) reads on with nothing owed, so the bounds count only answers a peer has not read;
// one that calls receive() again without writing takes the next frame, and an answer past
// its bound ends the connection (ENHANCE_YOUR_CALM).
//
// Errors (RFC 9113 5.4): a connection error queues GOAWAY with its code and returns a
// connection_error event; afterwards the caller writes the control frames out and closes.
// A stream error queues RST_STREAM and returns a stream_error event naming the stream.
//
// Abuse limits (decision 0048), each counted in `stats` and ending the connection with
// ENHANCE_YOUR_CALM unless noted: field blocks over max_field_block (COMPRESSION_ERROR)
// or over max_continuations frames; lists over max_header_list_size are decoded, dropped and
// reported (`too_large`); resets of unfinished streams past reset_budget, the peer's and
// those its frames make a server send (CVE-2025-8671); owed PING and SETTINGS answers and
// RST_STREAM frames past their bounds; control frames past control_frame_budget without
// progress; walks over all open streams that the peer has not paid for (walks_free).
//
// Work: for a frame its length, and of the open streams those on the way to the one it names
// (stream_tree.hpp: at most 31, mostly the logarithm of their number), also for next_stream()
// and for what it leads to. Two frames change every open stream and walk over them all, because
// the protocol says so: a SETTINGS that changes the initial window, and a server's GOAWAY.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/core/intrusive.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http2/detail/stream_tree.hpp>
#include <vtr/http2/frame.hpp>
#include <vtr/http2/hpack.hpp>
#include <vtr/http2/priority.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::http2 {

enum class role : std::uint8_t { server, client };

inline constexpr std::uint32_t no_limit = ~std::uint32_t{0}; // config's max_concurrent_streams

struct config {
  role side = role::server;
  // Advertised in our SETTINGS and enforced.
  // Our decoder's table: its storage grows to it as the peer fills it.
  std::uint32_t header_table_size = 4096;
  std::uint32_t initial_window_size = default_window;
  std::uint32_t max_frame_size = min_max_frame_size;
  // The octets of a field section, each field counted as its name, its value and 32 (RFC 9113
  // 6.5.2).
  std::uint32_t max_header_list_size = 16384;
  // Streams open at once; with `no_limit` as many as the peer opens, and our SETTINGS say
  // nothing of it. A client's own streams count too.
  std::uint32_t max_concurrent_streams = no_limit;
  // The connection-level receive window, opened with a WINDOW_UPDATE at the start.
  std::uint32_t connection_window = 1u << 20;
  // Our encoder's dynamic table, whose storage grows to it as fields are sent; 0: none.
  std::uint32_t encoder_table_size = 0;
  // Octets of one field block, as it comes (HEADERS with its CONTINUATION frames).
  std::uint32_t max_field_block = 16384;
  // Abuse limits (decision 0048).
  std::uint32_t max_continuations = 32; // CONTINUATION frames per field block
  // Server: resets of the peer's unfinished streams, its own and those its frames make us
  // send; one earned back per stream answered in full.
  std::uint32_t reset_budget = 200;
  std::uint32_t control_frame_budget = 1000; // frames without progress
  std::uint32_t max_pending_pings = 4;
  std::uint32_t max_pending_settings_acks = 4;

  // Refuses settings outside RFC 9113 6.5.2's ranges (an initial window over 2^31 - 1, a
  // frame size outside 2^14 to 2^24 - 1), a connection window under the initial 65,535 or
  // over 2^31 - 1, a header list size or field block of 0, no streams, and a budget of 0 for
  // control frames, PINGs or SETTINGS acknowledgements (the first would end any). One built
  // with an invalid config starts failed (counted in connection_errors) and writes nothing,
  // not even its SETTINGS.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return initial_window_size <= max_window && max_frame_size >= min_max_frame_size &&
           max_frame_size <= max_max_frame_size && connection_window >= default_window &&
           connection_window <= max_window && max_header_list_size > 0 && max_field_block > 0 &&
           max_concurrent_streams > 0 && control_frame_budget > 0 && max_pending_pings > 0 &&
           max_pending_settings_acks > 0;
  }
};

struct stats {
  std::uint64_t frames_received = 0, streams_opened = 0, streams_refused = 0, resets_received = 0,
                resets_sent = 0, stream_errors = 0, connection_errors = 0,
                too_large_lists = 0, // field lists over max_header_list_size (431 or reset)
      oversized_blocks = 0,          // field blocks over max_field_block
      continuation_floods = 0,       // more than max_continuations in a block
      rapid_resets = 0,              // reset_budget exhausted
      control_floods = 0,            // control_frame_budget exhausted
      walk_floods = 0,               // walks_free exhausted, and too few streams ended
      ping_floods = 0, settings_floods = 0, reset_floods = 0, // owed answers past bounds
      ignored_frames = 0, // on streams we reset, or above our GOAWAY
      table_refusals = 0; // the decoder's table refused storage (COMPRESSION_ERROR)
};

enum class stream_state : std::uint8_t {
  idle_prioritized, // idle, with a PRIORITY_UPDATE buffered (RFC 9218 7.1)
  open,
  half_closed_local,  // we sent END_STREAM
  half_closed_remote, // the peer sent END_STREAM
};

// A stream that is open, or that has only a priority yet. The connection's own are the links: as a
// timer_node it stands in a line (src/connection_lines.cpp), which is ordered by `when`, and as a
// list_hook among the streams whose WINDOW_UPDATE is due.
struct stream_record : time::timer_node, list_hook {
  std::uint32_t id = 0;
  stream_state state = stream_state::open;
  bool headers_received = false; // the initial (final, for a client) field section
  bool has_content_length = false;
  bool want_end = false;      // set_pending: END_STREAM after the pending bytes
  bool response_done = false; // server: we sent END_STREAM (for the reset budget)
  bool head_request = false;  // client: a HEAD request (its response has no content)
  priority prio{};
  std::uint8_t line = 0;          // the connection's own: in which it stands, when it is armed()
  std::uint32_t recv_unacked = 0; // consumed and not yet returned by WINDOW_UPDATE
  std::int64_t send_window = 0;   // may go negative after a SETTINGS change (6.9.2)
  std::int64_t recv_window = 0;
  std::uint64_t content_length = 0, data_received = 0;
  std::uint64_t pending = 0;    // bytes the caller wants to send (scheduling)
  std::uint64_t served = 0;     // round-robin order among incremental streams
  stream_record* below[2] = {}; // the connection's own (detail/stream_tree.hpp)
};

// The RST_STREAM frames owed past which receive() stops before the next frame (the header
// comment, "Owed answers and reading").
inline constexpr std::uint32_t resets_owed_bound = 16;

// How many streams that we have reset are remembered before the peer is asked whether it has read
// that (a PING, whose answer comes after what it had sent before). Few clients get there. So many
// RST_STREAM frames owed, when the peer's frame asks for one more, end the connection.
inline constexpr std::uint32_t resets_before_ping = 100;
// The newest stay remembered also after the answer: a client of several threads may send a frame
// on one of them after the thread that answered. They don't count for the question.
inline constexpr std::uint32_t resets_kept = 116;
// For a peer that does not answer the PING: with resets_kept + resets_before_ping more than it may
// have streams, or than this when that is without a limit, the oldest is forgotten.
inline constexpr std::uint32_t resets_most = 65536;

// What the peer can have us do to every open stream (the header comment, "Work"): so often for
// nothing, and then only for as many streams that have ended as the walk goes over. One over no
// more than walk_unpaid streams is a frame like any other.
inline constexpr std::uint32_t walks_free = 16;
inline constexpr std::uint32_t walk_unpaid = 100;

// The streams that have only a priority yet. Of more nothing is kept (RFC 9218 2: it is a hint).
inline constexpr std::uint32_t only_prioritized_most = 1000;

// How many streams a client opens before the server's SETTINGS have said how many it may: what the
// RFC asks a server to permit at least (RFC 9113 6.5.2).
inline constexpr std::uint32_t streams_before_settings = 100;

// A stream that we reset: what is in flight on it is no error (RFC 9113 5.1).
struct reset_record {
  std::uint32_t id = 0; // 0: a later reset of the same stream has its own record
  bool owed = true;     // its RST_STREAM is not written yet
  error_code code = error_code::no_error;
  reset_record* next = nullptr; // the one reset after it
  reset_record* below[2] = {};  // detail/stream_tree.hpp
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
  bool trailers = false; // a trailer section
  bool interim = false;  // client: a 1xx response
  // Over max_header_list_size: no fields, and of the pseudo fields the method alone, unchecked,
  // when it came before the limit (a server answers 431).
  bool too_large = false;
};

struct receive_result {
  std::size_t consumed = 0;
  event ev;
  // receive() stopped before a frame with answers owed at their bound (ev is none): write
  // them, then call it again (the header comment, "Owed answers and reading").
  bool control_due = false;
  // receive() stopped before a HEADERS that opens a stream (ev is none): hold_new_streams.
  bool stream_held = false;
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

struct connection_test_access; // defined by the tests alone: their reach into stream IDs

class connection {
public:
  // A connection whose config is not valid() starts failed. `memory` (its `take` and `give`; the
  // pages are not used) gives all that the connection needs while it lasts; null: the default
  // heap. All three must outlive the connection.
  connection(const config& cfg, stats& s, alloc::page_supply* memory = nullptr) noexcept;
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;
  ~connection();

  // --- input --------------------------------------------------------------------------
  // The fewest octets of input a caller that says `in_full` gives: a frame header and
  // the longest fixed part a frame taken in pieces needs first.
  static constexpr std::size_t min_full_input = 64;
  // `in_full`: `in` is all the caller can hold now, at least min_full_input octets, so a
  // frame longer than it is taken in pieces (the header comment, "Input"). Without it a
  // frame is taken only whole.
  receive_result receive(std::span<const std::byte> in, bool in_full = false) noexcept;
  // The fields of the last event are done with: their room goes back (some 32 KiB with the
  // default max_header_list_size). Without this the connection keeps it for the next list.
  void release_fields() noexcept {
    if (list_ != nullptr)
      give_list();
  }
  // Whether the last event's fields still have their room.
  [[nodiscard]] bool holds_fields() const noexcept { return list_ != nullptr; }
  // While `hold`, receive() stops before each HEADERS that opens a stream, and so before all
  // that comes after it: for a server that has no room for a request yet, and will soon.
  void hold_new_streams(bool hold) noexcept { hold_new_streams_ = hold; }
  // Returns `n` received DATA bytes of `stream` to the flow-control windows (WINDOW_UPDATE
  // when half of a window is used). Call once the bytes have been handled.
  void consume(std::uint32_t stream, std::size_t n) noexcept;
  // consume()'s halves, for a caller that holds a stream's bytes after the connection is
  // done with them (a server streaming a body to its handler): the connection window
  // reopens when the bytes are stored, the stream's only when its reader has taken them.
  void consume_connection(std::size_t octets) noexcept;
  void consume_stream(std::uint32_t stream, std::size_t octets) noexcept;

  // --- output -------------------------------------------------------------------------
  [[nodiscard]] bool wants_control() const noexcept;
  // Owed answers are at a bound: receive() takes no frame until they are written (once
  // more, without writing them, and an answer past its bound ends the connection).
  [[nodiscard]] bool control_due() const noexcept;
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
  // no_error the open streams finish; with another code the connection fails. A server's
  // graceful shutdown takes two steps (RFC 9113 6.8): a GOAWAY of 2^31-1 and a PING, then
  // the final GOAWAY with the last stream received at that PING's ACK, or at a second call
  // (a peer that never acknowledges); going_away() is true from the final one.
  void shutdown(error_code code = error_code::no_error) noexcept;

  // --- scheduling (RFC 9218) ------------------------------------------------------------
  // Declares what the caller has to send on `stream` (bytes, and whether END_STREAM
  // follows them); next_stream() considers it.
  void set_pending(std::uint32_t stream, std::uint64_t bytes, bool end) noexcept;
  // The stream to send DATA on next: the most urgent; within one urgency the lowest
  // non-incremental ID and the incremental ones round robin, alternating between the two
  // kinds so neither starves. 0 when nothing can be sent (windows closed, nothing pending).
  // It looks at four streams at most.
  [[nodiscard]] std::uint32_t next_stream() const noexcept;

  // --- state ----------------------------------------------------------------------------
  [[nodiscard]] bool failed() const noexcept { return failed_; }
  [[nodiscard]] bool going_away() const noexcept { return goaway_sent_ || failed_; }
  // What receive() has taken ends inside something that is to come in one go: the peer's
  // preface with its SETTINGS (from the start on), a field block whose CONTINUATION is still
  // due, or a frame in pieces that is not DATA. A caller bounds how long that lasts.
  [[nodiscard]] bool amid_head() const noexcept {
    return !settings_received_ || in_block_ ||
           (piece_.kind != piece_kind::none && piece_.kind != piece_kind::data);
  }
  // shutdown() was called: from the first of a server's two GOAWAY frames.
  [[nodiscard]] bool shutting_down() const noexcept { return goaway_first_ || going_away(); }
  [[nodiscard]] bool peer_going_away() const noexcept { return peer_goaway_; }
  [[nodiscard]] std::uint32_t active_streams() const noexcept;
  // The most streams the peer may have open at once (config::max_concurrent_streams).
  [[nodiscard]] std::uint32_t stream_limit() const noexcept { return cfg_->max_concurrent_streams; }
  // The record of an open stream, valid until it ends; null when it isn't open.
  [[nodiscard]] const stream_record* find(std::uint32_t stream) const noexcept;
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
  friend struct connection_test_access; // the last stream IDs without 2^30 requests first
  // All memory but that of HPACK's tables, which take it from memory_ themselves.
  [[nodiscard]] void* take(std::size_t bytes) noexcept;
  void give(void* block, std::size_t bytes) noexcept;
  void give_block() noexcept;
  void give_list() noexcept;
  // A record for stream `id`, which is open from here on; null at the limit on streams.
  stream_record* begin_stream(std::uint32_t id) noexcept;
  void close(stream_record& s) noexcept;
  // Ends the stream: its record goes. Whatever ends one comes here.
  void drop(stream_record& s) noexcept;
  // The lines of streams that can send (src/connection_lines.cpp). line_up() puts a stream into
  // its line or takes it out, after each change of what it has to send, its window, its priority
  // or its state.
  void line_up(stream_record& s) noexcept;
  void enter_line(stream_record& s, unsigned line, std::int64_t place) noexcept;
  void leave_line(stream_record& s) noexcept;
  [[nodiscard]] stream_record* first_of(unsigned line) const noexcept {
    return static_cast<stream_record*>(lines_[line].first());
  }
  // Puts the stream among those whose WINDOW_UPDATE is due, when it is.
  void owe_window(stream_record& s) noexcept;
  [[nodiscard]] bool peer_initiated(std::uint32_t id) const noexcept;
  [[nodiscard]] bool idle(std::uint32_t id) const noexcept;
  [[nodiscard]] bool recently_reset(std::uint32_t id) const noexcept;
  // Our streams' receive window becomes `size`: each open stream's moves by the difference
  // (RFC 9113 6.9.2).
  void set_local_window(std::uint32_t size) noexcept;
  event fail(error_code e) noexcept;
  event stream_fail(std::uint32_t id, error_code e) noexcept;
  // Records the reset, its RST_STREAM owed (one that is owed already is not owed twice).
  void owe_reset(std::uint32_t id, error_code e) noexcept;
  void forget_oldest_reset() noexcept;
  // The peer has answered our PING behind the resets: it has read those before it.
  void resets_were_read() noexcept;
  bool spend_control() noexcept;
  // Whether the peer may have us go over every open stream once more; pays for it.
  bool may_walk() noexcept;
  void progress() noexcept { control_left_ = cfg_->control_frame_budget; }

  // Whether `h` may come now: the peer's first frame is its SETTINGS (3.4), and only
  // CONTINUATION continues a field block (6.10). True when it may not (a PROTOCOL_ERROR).
  [[nodiscard]] bool out_of_order(const frame_header& h) const noexcept;
  event on_frame(const frame_header& h, std::span<const std::byte> p) noexcept;
  // A frame longer than the input (receive's in_full): checks its header and what `p` (the
  // input after it) holds of its fixed part, takes that part (`taken`), and sets piece_.
  event start_piece(const frame_header& h, std::span<const std::byte> p,
                    std::size_t& taken) noexcept;
  // The next octets of piece_'s frame from `p` (`taken` of them); an event for them, or none.
  event take_piece(std::span<const std::byte> p, std::size_t& taken) noexcept;
  event on_data(const frame_header& h, std::span<const std::byte> p) noexcept;
  // A DATA frame's checks and flow control for its whole length, `data_size` octets of it
  // the payload without padding. `deliver` says whether its payload goes to the stream
  // (else it is dropped); the event is an error's, or none.
  event start_data(const frame_header& h, std::size_t data_size, stream_record*& to,
                   bool& deliver) noexcept;
  // The data event for `data` of stream `id` (`to`: its record, or null once it is closed),
  // ending the remote side with `end`.
  event data_event(stream_record* to, std::uint32_t id, std::span<const std::byte> data,
                   bool end) noexcept;
  event on_headers(const frame_header& h, std::span<const std::byte> p) noexcept;
  // A HEADERS frame's checks; its fragment's offset in the payload (`prefix`) and padding,
  // and a field block started; the event is an error's, or none.
  event start_headers(const frame_header& h, std::span<const std::byte> p, std::size_t& prefix,
                      std::size_t& pad) noexcept;
  event start_continuation(const frame_header& h) noexcept;
  // Room for `octets` more of the block, and a copy of them into it.
  void make_block_room(std::size_t octets) noexcept;
  void append_block(std::span<const std::byte> fragment) noexcept;
  event on_continuation(const frame_header& h, std::span<const std::byte> p) noexcept;
  // The gathered block is whole: decoded, and its room given back.
  event on_gathered_block() noexcept;
  // A whole block: its event, and the decoded list's room given back unless the event has it.
  event on_block(std::span<const std::byte> block) noexcept;
  event decode_block(std::span<const std::byte> block) noexcept;
  event on_priority(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_rst_stream(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_settings(const frame_header& h, std::span<const std::byte> p) noexcept;
  // SETTINGS in three steps: its header's checks (`first`: the peer's first SETTINGS),
  // whole entries, and the end (the acknowledgement owed).
  event start_settings(const frame_header& h, bool& first) noexcept;
  event settings_entries(std::span<const std::byte> entries, bool first) noexcept;
  event end_settings(bool first) noexcept;
  // A PRIORITY_UPDATE's checks on its first four octets; the stream it names in `id`.
  event priority_update_target(const frame_header& h, std::span<const std::byte> p,
                               std::uint32_t& id) noexcept;
  event on_ping(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_goaway(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_window_update(const frame_header& h, std::span<const std::byte> p) noexcept;
  event on_priority_update(const frame_header& h, std::span<const std::byte> p) noexcept;
  // The decoded list's room, taken when there is none.
  [[nodiscard]] std::span<http::field> list_fields() noexcept;
  [[nodiscard]] std::span<char> list_text() noexcept;
  event request_headers(stream_record* s, std::uint32_t id, const hpack::decoded& d) noexcept;
  event response_headers(stream_record& s, const hpack::decoded& d) noexcept;
  event trailer_headers(stream_record& s, const hpack::decoded& d) noexcept;
  bool join_cookies(std::size_t& count) noexcept;
  // The peer, or we, have sent the stream's end: `s` is gone when both have.
  void end_remote(stream_record& s) noexcept;
  void end_local(stream_record& s) noexcept;
  std::expected<std::size_t, send_error> encode_block(std::uint32_t stream, const header_list& h,
                                                      bool end_stream,
                                                      std::span<std::byte> out) noexcept;

  const config* cfg_;
  alloc::page_supply* memory_;
  stats* stats_;
  detail::stream_tree<stream_record> streams_; // with those that have only a priority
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
  // In effect: ours from when it was sent when larger, from its acknowledgement when smaller.
  std::uint32_t local_initial_window_ = default_window;
  std::uint32_t peer_initial_window_ = default_window;
  std::uint32_t peer_max_frame_ = min_max_frame_size;
  std::uint32_t peer_max_streams_ = streams_before_settings;
  std::uint32_t settings_unacked_ = 0; // our SETTINGS frames not yet acknowledged
  std::uint32_t reset_left_, control_left_;
  // may_walk's: the walks for nothing that are left, and the streams that have ended and paid for
  // none yet (at most no_limit).
  std::uint32_t walks_left_ = walks_free, streams_ended_ = 0;
  std::uint64_t served_counter_ = 0;
  std::uint8_t prefer_incremental_ = 0; // per urgency, alternation (bit per level)
  // Four lines of streams that can send, and that of those that have only a priority yet, by
  // their ID (src/connection_lines.cpp).
  static constexpr unsigned only_prioritized = 4;
  std::array<time::timer_heap, 5> lines_{};
  intrusive_list<stream_record> windows_owed_; // whose WINDOW_UPDATE is due

  // A frame taken in pieces (receive's in_full), set by start_piece and taken down by
  // take_piece: which kind of payload, the frame's header, its octets still to come and,
  // of those, the trailing padding (dropped). kind none: no frame in pieces.
  enum class piece_kind : std::uint8_t { none, data, block, settings, skip };
  struct frame_piece {
    piece_kind kind = piece_kind::none;
    bool first_settings = false; // settings: the peer's first SETTINGS
    frame_header header{};
    std::uint32_t left = 0, pad = 0;
  };
  frame_piece piece_{};

  // A field block in progress (HEADERS then CONTINUATION).
  bool in_block_ = false;
  std::uint32_t block_stream_ = 0, block_size_ = 0, continuations_ = 0;
  bool block_end_stream_ = false, block_self_dependent_ = false;
  std::uint32_t block_room_ = 0; // octets at block_, which holds block_size_
  std::byte* block_ = nullptr;   // only while a block is gathered from several pieces
  // The last decoded list: its fields, then their text. Null once it is released.
  std::byte* list_ = nullptr;

  // Owed control frames.
  bool settings_owed_ = true, conn_window_owed_ = false;
  std::uint32_t settings_acks_owed_ = 0;
  std::array<std::array<std::byte, 8>, 8> pings_{};
  std::uint32_t pings_owed_ = 0;
  // The streams that we reset, a chain of resets_held_ from the oldest to the newest. The last
  // resets_owed_ of them, from reset_owed_first_ on, still owe their RST_STREAM. A frame in flight
  // on one is processed minimally (5.1), and only what a peer sent before it read the RST_STREAM
  // can be in flight: so of the oldest resets_asked_, which stood before the last PING of ours,
  // all but the newest resets_kept go when its answer comes.
  detail::stream_tree<reset_record> resets_;
  reset_record *reset_first_ = nullptr, *reset_last_ = nullptr, *reset_owed_first_ = nullptr;
  std::uint32_t resets_held_ = 0, resets_owed_ = 0, resets_asked_ = 0;
  enum class asking : std::uint8_t { no, owed, sent } reset_ping_ = asking::no;
  // receive() stopped for owed answers and the caller has not written since: the next
  // receive() takes the frame (control_due).
  bool held_ = false;
  bool hold_new_streams_ = false; // the caller's (hold_new_streams)
  bool goaway_owed_ = false;
  error_code goaway_code_ = error_code::no_error;
  // A server's graceful shutdown (RFC 9113 6.8): the first GOAWAY (2^31-1, NO_ERROR) is
  // queued or sent, and `goaway_sent_` is still false until the final one is queued: at the
  // ACK of the PING sent after the first (`goaway_ping_owed_` until written), or at a
  // second shutdown().
  bool goaway_first_ = false, goaway_ping_owed_ = false;
  // The opaque data of that PING: its ACK queues the final GOAWAY.
  static constexpr std::byte goaway_ping[8] = {std::byte{'g'}, std::byte{'o'}, std::byte{'a'},
                                               std::byte{'w'}, std::byte{'a'}, std::byte{'y'},
                                               std::byte{'0'}, std::byte{'1'}};
  // That of the PING behind our RST_STREAM frames (resets_asked_).
  static constexpr std::byte reset_ping[8] = {std::byte{'r'}, std::byte{'e'}, std::byte{'s'},
                                              std::byte{'e'}, std::byte{'t'}, std::byte{'s'},
                                              std::byte{'0'}, std::byte{'1'}};
  void final_goaway() noexcept;
  // Streams that ended recently: a HEADERS on one is STREAM_CLOSED (5.1); on an ID never
  // used below the last, PROTOCOL_ERROR (5.1.1).
  static constexpr std::uint32_t recent_closes = 32;
  std::array<std::uint32_t, recent_closes> closed_{};
  std::uint32_t closed_at_ = 0;
};

} // namespace vtr::http2
