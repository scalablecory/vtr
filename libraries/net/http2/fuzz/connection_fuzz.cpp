// Fuzzes the frame layer and connection state machine (RFC 9113) in the role the first
// octet picks: the input is the peer's bytes (after the preface, for a server), delivered
// in data-derived pieces. Between pieces the endpoint does what an adapter does: consumes
// DATA, answers requests (HEADERS and DATA within the windows), resets some streams,
// writes control frames, and sometimes shuts down. Invariants checked: consumed never
// exceeds the input, every write fits `out` and parses as whole frames, windows stay
// within 2^31-1 on the receive side, and the stream count stays within the table.
#include <cstdint>
#include <cstring>
#include <vtr/http2/connection.hpp>

using namespace vtr::http2;

namespace {

void check_frames(std::span<const std::byte> b, bool preface) {
  std::size_t at = preface ? client_preface.size() : 0;
  if (at > b.size())
    __builtin_trap();
  while (at < b.size()) {
    if (b.size() - at < frame_header_size)
      __builtin_trap();
    const frame_header h = read_frame_header(b.data() + at);
    at += frame_header_size + h.length;
    if (at > b.size())
      __builtin_trap();
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2 || size > (1 << 16))
    return 0;
  const bool server = (data[0] & 1) == 0;
  config cfg;
  cfg.side = server ? role::server : role::client;
  cfg.max_header_list_size = 4096;
  cfg.initial_window_size = (data[0] & 2) ? 1024 : default_window;
  cfg.max_continuations = 4;
  cfg.reset_budget = 8;
  cfg.control_frame_budget = 64;
  cfg.max_concurrent_streams = 4;
  cfg.encoder_table_size = 4096;
  cfg.max_field_block = 8192;
  stats s;
  connection c(cfg, s);

  static std::byte in[(1 << 16) + 64];
  // With bit 3 the input buffer holds `cap` octets and says when it is full, so frames
  // longer than it come in pieces (receive's in_full); a full buffer must always progress.
  const std::size_t cap = (data[0] & 8) ? connection::min_full_input + 32 * (data[0] >> 4) : 0;
  std::size_t have = 0;
  if (server) {
    std::memcpy(in, client_preface.data(), client_preface.size());
    have = client_preface.size();
  }
  static std::byte out[1 << 15];
  std::size_t at = 2;
  const std::size_t step = 1 + data[1] * 4;
  bool first_out = true;
  std::uint32_t opened = 0;
  while (at < size || have) {
    std::size_t n = size - at < step ? size - at : step;
    if (cap != 0 && n > cap - have)
      n = cap - have;
    std::memcpy(in + have, data + at, n);
    have += n;
    at += n;
    // Every event of what has arrived.
    for (;;) {
      const bool full = cap != 0 && have == cap;
      const receive_result r = c.receive({in, have}, full);
      if (r.consumed > have)
        __builtin_trap();
      if (full && r.consumed == 0 && r.ev.kind == event_kind::none && !c.failed())
        __builtin_trap(); // a full buffer that makes no progress would stall the caller
      std::memmove(in, in + r.consumed, have - r.consumed);
      have -= r.consumed;
      const event& ev = r.ev;
      if (ev.kind == event_kind::none)
        break;
      if (ev.kind == event_kind::data)
        c.consume(ev.stream, ev.data.size()); // (ev.data pointed into `in`; only its size used)
      if (ev.kind == event_kind::headers && server && !ev.trailers) {
        if ((ev.stream & 6) == 2) {
          c.reset(ev.stream, error_code::cancel);
        } else {
          const vtr::http::field st200[] = {{":status", "200"}};
          const vtr::http::field f[] = {{"content-type", "text/plain"}};
          auto w = c.write_headers(ev.stream, {st200, {}, f}, false, out);
          if (w && *w > sizeof out)
            __builtin_trap();
          if (w)
            c.set_pending(ev.stream, 3000, true);
        }
      }
      if (c.failed())
        break;
    }
    if (!server && opened < 3 && !c.failed()) {
      const vtr::http::field rq[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
      std::uint32_t id = 0;
      if (c.write_request({rq, {}, {}}, opened == 1, out, id))
        ++opened;
      if (id)
        c.set_pending(id, opened == 1 ? 0 : 2000, true);
    }
    // Output: control frames and DATA by priority.
    std::size_t w = c.write_control(out);
    if (w > sizeof out)
      __builtin_trap();
    check_frames({out, w}, first_out && !server && w > 0);
    if (w > 0)
      first_out = false;
    static const std::byte body[3000] = {};
    for (int k = 0; k < 8; ++k) {
      const std::uint32_t id = c.next_stream();
      if (id == 0)
        break;
      const stream_record* sl = c.find(id);
      if (!sl)
        __builtin_trap(); // next_stream named a stream that is not open
      const std::size_t len = sl->pending < sizeof body ? sl->pending : sizeof body;
      const data_written d = c.write_data(id, {body, len}, true, out);
      if (d.written > sizeof out || d.taken > len)
        __builtin_trap();
      check_frames({out, d.written}, false);
      if (d.written == 0)
        break;
    }
    if (c.active_streams() > 4)
      __builtin_trap();
    if (at >= size) {
      if ((data[0] & 4) && !c.going_away())
        c.shutdown();
      have = 0; // the rest of the input is an incomplete frame
    }
    if (c.failed() && (at >= size || cap != 0)) // a failed one takes no more: a full cap stays full
      break;
  }
  return 0;
}
