// The HTTP/2 connection's input (RFC 9113 4, 6): the preface, framing, and every frame
// type but the field blocks (connection_headers.cpp). See connection.hpp.
#include <algorithm>
#include <cstring>
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

// --- input ------------------------------------------------------------------------------

receive_result connection::receive(std::span<const std::byte> in, bool in_full) noexcept {
  receive_result r;
  for (;;) {
    if (failed_)
      return r;
    const std::span<const std::byte> rest = in.subspan(r.consumed);
    if (piece_.kind != piece_kind::none) { // the rest of a frame taken in pieces
      std::size_t taken = 0;
      r.ev = take_piece(rest, taken);
      r.consumed += taken;
      if (r.ev.kind != event_kind::none || taken == 0)
        return r;
      continue;
    }
    if (!preface_done_) {
      const std::size_t k = std::min(rest.size(), client_preface.size());
      for (std::size_t i = 0; i < k; ++i)
        if (static_cast<char>(rest[i]) != client_preface[i]) {
          r.ev = fail(error_code::protocol_error);
          return r;
        }
      if (k < client_preface.size())
        return r;
      r.consumed += client_preface.size();
      preface_done_ = true;
      continue;
    }
    if (rest.size() < frame_header_size)
      return r;
    const frame_header h = read_frame_header(rest.data());
    if (h.length > cfg_->max_frame_size) {
      r.ev = fail(error_code::frame_size_error);
      return r;
    }
    // Owed answers at a bound: the frame waits for them to be written, once (connection.hpp,
    // "Owed answers and reading").
    if (!held_ && control_due()) {
      held_ = true;
      r.control_due = true;
      return r;
    }
    if (hold_new_streams_ && h.type == frame_type::headers && h.stream > last_peer_stream_) {
      r.stream_held = true;
      return r;
    }
    if (rest.size() < frame_header_size + h.length) {
      // In pieces only from a caller that can hold no more, with its fixed part in `rest`.
      if (!in_full || rest.size() < min_full_input)
        return r;
      ++stats_->frames_received;
      std::size_t taken = 0;
      r.ev = start_piece(h, rest.subspan(frame_header_size), taken);
      r.consumed += frame_header_size + taken;
      if (r.ev.kind != event_kind::none)
        return r;
      continue; // its payload so far
    }
    r.consumed += frame_header_size + h.length;
    ++stats_->frames_received;
    r.ev = on_frame(h, rest.subspan(frame_header_size, h.length));
    if (r.ev.kind != event_kind::none)
      return r;
  }
}

bool connection::out_of_order(const frame_header& h) const noexcept {
  // The peer's preface ends with a SETTINGS frame (3.4).
  if (!settings_received_ && (h.type != frame_type::settings || (h.flags & flags::ack)))
    return true;
  // A field block is contiguous: only its CONTINUATION frames may follow (6.10).
  return in_block_ && h.type != frame_type::continuation;
}

event connection::on_frame(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (out_of_order(h))
    return fail(error_code::protocol_error);
  switch (h.type) {
  case frame_type::data:
    return on_data(h, p);
  case frame_type::headers:
    return on_headers(h, p);
  case frame_type::priority:
    return on_priority(h, p);
  case frame_type::rst_stream:
    return on_rst_stream(h, p);
  case frame_type::settings:
    return on_settings(h, p);
  case frame_type::push_promise:
    // A server never receives one; a client disabled push (SETTINGS_ENABLE_PUSH = 0).
    return fail(error_code::protocol_error);
  case frame_type::ping:
    return on_ping(h, p);
  case frame_type::goaway:
    return on_goaway(h, p);
  case frame_type::window_update:
    return on_window_update(h, p);
  case frame_type::continuation:
    return on_continuation(h, p);
  case frame_type::priority_update:
    return on_priority_update(h, p);
  case frame_type::altsvc: // a server ignores one (RFC 7838 4); a client keeps no alternatives
    break;
  }
  // Unknown types are ignored (4.1, 5.5).
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::on_data(const frame_header& h, std::span<const std::byte> p) noexcept {
  std::span<const std::byte> data = p;
  if (h.stream != 0 && (h.flags & flags::padded) && !p.empty()) {
    const auto pad = static_cast<std::uint8_t>(p[0]);
    if (pad < p.size())
      data = p.subspan(1, p.size() - 1 - pad);
  }
  stream_record* s = nullptr;
  bool deliver = false;
  if (event e = start_data(h, data.size(), s, deliver); !deliver)
    return e;
  return data_event(s, h.stream, data, (h.flags & flags::end_stream) != 0);
}

event connection::start_data(const frame_header& h, std::size_t data_size, stream_record*& to,
                             bool& deliver) noexcept {
  deliver = false;
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  if (h.flags & flags::padded) {
    if (h.length == 0)
      return fail(error_code::frame_size_error);
    if (data_size + 1 > h.length)
      return fail(error_code::protocol_error); // 6.1: padding as long as the payload
  }
  // The whole payload counts against the connection window, whatever the stream (6.9).
  if (h.length > conn_recv_)
    return fail(error_code::flow_control_error);
  conn_recv_ -= h.length;
  const std::uint32_t overhead = h.length - static_cast<std::uint32_t>(data_size);
  stream_record* target = streams_.find(h.stream);
  if (!target || target->state == stream_state::idle_prioritized) {
    conn_unacked_ += h.length; // nobody consumes it: return it at once
    if (idle(h.stream))
      return fail(error_code::protocol_error); // 5.1: DATA on an idle stream
    if (recently_reset(h.stream) || (goaway_sent_ && h.stream > goaway_last_)) {
      ++stats_->ignored_frames;
      return {};
    }
    return fail(error_code::stream_closed);
  }
  if (target->state == stream_state::half_closed_remote) {
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::stream_closed); // 5.1
  }
  if (!target->headers_received) { // DATA before the (final) field section: malformed
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::protocol_error);
  }
  if (h.length > target->recv_window) {
    conn_unacked_ += h.length;
    return stream_fail(h.stream, error_code::flow_control_error);
  }
  target->recv_window -= h.length;
  target->recv_unacked += overhead; // padding is returned at once
  conn_unacked_ += overhead;
  target->data_received += data_size;
  const bool end = (h.flags & flags::end_stream) != 0;
  if (target->has_content_length && !target->head_request &&
      (target->data_received > target->content_length ||
       (end && target->data_received != target->content_length))) {
    conn_unacked_ += static_cast<std::uint32_t>(data_size);
    return stream_fail(h.stream, error_code::protocol_error); // 8.1.1
  }
  if (data_size != 0 || end)
    progress();
  else if (!spend_control())
    return fail(error_code::enhance_your_calm); // empty DATA frames without END_STREAM
  if (overhead)
    owe_window(*target);
  to = target;
  deliver = true;
  return {};
}

event connection::data_event(stream_record* to, std::uint32_t id, std::span<const std::byte> data,
                             bool end) noexcept {
  if (end && to != nullptr)
    end_remote(*to);
  if (data.empty() && !end)
    return {};
  event ev;
  ev.kind = event_kind::data;
  ev.stream = id;
  ev.end_stream = end;
  ev.data = data;
  return ev;
}

void connection::consume(std::uint32_t stream, std::size_t n) noexcept {
  consume_connection(n);
  consume_stream(stream, n);
}

void connection::consume_connection(std::size_t n) noexcept {
  conn_unacked_ += static_cast<std::uint32_t>(n);
}

void connection::consume_stream(std::uint32_t stream, std::size_t n) noexcept {
  stream_record* s = streams_.find(stream);
  if (!s || (s->state != stream_state::open && s->state != stream_state::half_closed_local))
    return; // no more DATA comes on it: no stream WINDOW_UPDATE
  s->recv_unacked += static_cast<std::uint32_t>(n);
  owe_window(*s);
}

event connection::on_priority(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream == 0)
    return fail(error_code::protocol_error);
  if (p.size() != 5)
    return stream_fail(h.stream, error_code::frame_size_error); // 6.3
  if ((read_u32(p.data()) & 0x7fffffff) == h.stream)
    return stream_fail(h.stream, error_code::protocol_error); // 5.3.1
  // RFC 9113's priority signals are ignored (5.3.2; RFC 9218 priorities are used).
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::on_rst_stream(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 4)
    return fail(error_code::frame_size_error);
  if (h.stream == 0 || idle(h.stream))
    return fail(error_code::protocol_error); // 6.4
  ++stats_->resets_received;
  stream_record* s = streams_.find(h.stream);
  if (!s || s->state == stream_state::idle_prioritized) {
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {};
  }
  if (cfg_->side == role::server && !s->response_done) {
    // Rapid reset (CVE-2023-44487): a budget of streams the peer abandons.
    if (reset_left_ == 0) {
      ++stats_->rapid_resets;
      return fail(error_code::enhance_your_calm);
    }
    --reset_left_;
  }
  s->response_done = false; // a reset earns nothing back
  close(*s);
  event ev;
  ev.kind = event_kind::reset;
  ev.stream = h.stream;
  ev.code = static_cast<error_code>(read_u32(p.data()));
  return ev;
}

void connection::set_local_window(std::uint32_t size) noexcept {
  const std::int64_t delta = static_cast<std::int64_t>(size) - local_initial_window_;
  if (delta == 0)
    return;
  local_initial_window_ = size;
  streams_.for_each([&](stream_record& s) {
    s.recv_window += delta;
    owe_window(s); // half of a smaller one may be used already
  });
}

event connection::on_settings(const frame_header& h, std::span<const std::byte> p) noexcept {
  bool first = false;
  if (event e = start_settings(h, first); e.kind != event_kind::none || (h.flags & flags::ack))
    return e;
  if (event e = settings_entries(p, first); e.kind != event_kind::none)
    return e;
  return end_settings(first);
}

event connection::start_settings(const frame_header& h, bool& first) noexcept {
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if (h.flags & flags::ack) {
    if (h.length != 0)
      return fail(error_code::frame_size_error);
    if (settings_unacked_ == 0) {
      if (!spend_control())
        return fail(error_code::enhance_your_calm);
      return {};
    }
    --settings_unacked_;
    // Ours take effect (6.5.3).
    dec_.set_settings_max(cfg_->header_table_size);
    set_local_window(cfg_->initial_window_size); // a raise took effect when it was sent
    return {};
  }
  if (h.length % 6 != 0)
    return fail(error_code::frame_size_error);
  first = !settings_received_;
  settings_received_ = true;
  if (first)
    peer_max_streams_ = no_limit; // unless it names one (6.5.2)
  return {};
}

event connection::settings_entries(std::span<const std::byte> p, bool first) noexcept {
  // The streams' windows follow the initial one once, after all entries, however often a frame
  // names it. In between it may not have been too large for any of them either.
  const std::int64_t window_before = peer_initial_window_;
  std::int64_t highest = window_before;
  for (std::size_t i = 0; i + 6 <= p.size(); i += 6) {
    const auto id = static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[i]) << 8 |
                                               static_cast<std::uint16_t>(p[i + 1]));
    const std::uint32_t v = read_u32(p.data() + i + 2);
    switch (static_cast<setting_id>(id)) {
    case setting_id::header_table_size:
      enc_.set_peer_max(v);
      break;
    case setting_id::enable_push:
      if (v > 1 || (v == 1 && cfg_->side == role::client))
        return fail(error_code::protocol_error);
      break;
    case setting_id::max_concurrent_streams:
      peer_max_streams_ = v;
      break;
    case setting_id::initial_window_size:
      if (v > max_window)
        return fail(error_code::flow_control_error);
      highest = std::max<std::int64_t>(highest, v);
      peer_initial_window_ = v;
      break;
    case setting_id::max_frame_size:
      if (v < min_max_frame_size || v > max_max_frame_size)
        return fail(error_code::protocol_error);
      peer_max_frame_ = v;
      break;
    case setting_id::max_header_list_size:
      break; // advisory (10.5.1)
    case setting_id::no_rfc7540_priorities: {
      // RFC 9218 2.1: 0 or 1, and not changed after the first SETTINGS.
      if (v > 1)
        return fail(error_code::protocol_error);
      const bool on = v == 1;
      if (!first && on != peer_no_rfc7540_)
        return fail(error_code::protocol_error);
      peer_no_rfc7540_ = on;
      break;
    }
    default:
      break; // unknown settings are ignored (6.5.2)
    }
  }
  const std::int64_t delta = peer_initial_window_ - window_before;
  if (delta == 0 && highest == window_before)
    return {};
  if (!may_walk())
    return fail(error_code::enhance_your_calm);
  bool too_large = false;
  streams_.for_each([&](stream_record& s) {
    too_large = too_large || s.send_window + (highest - window_before) > max_window;
    s.send_window += delta;
    line_up(s);
  });
  return too_large ? fail(error_code::flow_control_error) : event{}; // 6.9.2
}

event connection::end_settings(bool first) noexcept {
  peer_no_rfc7540_known_ = true;
  if (!first && !spend_control())
    return fail(error_code::enhance_your_calm);
  if (settings_acks_owed_ >= cfg_->max_pending_settings_acks) {
    ++stats_->settings_floods;
    return fail(error_code::enhance_your_calm);
  }
  ++settings_acks_owed_;
  return {};
}

event connection::on_ping(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 8)
    return fail(error_code::frame_size_error);
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if ((h.flags & flags::ack) && reset_ping_ == asking::sent &&
      std::memcmp(p.data(), reset_ping, 8) == 0) {
    resets_were_read();
    return {};
  }
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  if (h.flags & flags::ack) {
    if (goaway_first_ && !goaway_sent_ && !failed_ && std::memcmp(p.data(), goaway_ping, 8) == 0)
      final_goaway(); // a round trip after the first GOAWAY (RFC 9113 6.8)
    return {};
  }
  if (pings_owed_ >= std::min(cfg_->max_pending_pings, static_cast<std::uint32_t>(pings_.size()))) {
    ++stats_->ping_floods;
    return fail(error_code::enhance_your_calm);
  }
  std::memcpy(pings_[pings_owed_++].data(), p.data(), 8);
  return {};
}

event connection::on_goaway(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (h.stream != 0)
    return fail(error_code::protocol_error);
  if (p.size() < 8)
    return fail(error_code::frame_size_error);
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  const std::uint32_t last = read_u32(p.data()) & 0x7fffffff;
  peer_goaway_ = true;
  if (cfg_->side == role::client && last < peer_goaway_last_) {
    if (!may_walk())
      return fail(error_code::enhance_your_calm);
    // Our streams above it were not processed: they end here (the caller may retry them).
    intrusive_list<stream_record> lost;
    streams_.for_each([&](stream_record& s) {
      if (s.id <= last)
        return;
      if (s.linked())
        windows_owed_.erase(s);
      lost.push_back(s);
    });
    while (stream_record* const s = lost.pop_front())
      drop(*s);
  }
  peer_goaway_last_ = std::min(peer_goaway_last_, last);
  event ev;
  ev.kind = event_kind::goaway;
  ev.last_stream = peer_goaway_last_;
  ev.code = static_cast<error_code>(read_u32(p.data() + 4));
  return ev;
}

event connection::on_window_update(const frame_header& h, std::span<const std::byte> p) noexcept {
  if (p.size() != 4)
    return fail(error_code::frame_size_error);
  const std::uint32_t inc = read_u32(p.data()) & 0x7fffffff;
  if (h.stream == 0) {
    if (inc == 0)
      return fail(error_code::protocol_error); // 6.9
    conn_send_ += inc;
    if (conn_send_ > max_window)
      return fail(error_code::flow_control_error); // 6.9.1
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {};
  }
  if (idle(h.stream))
    return fail(error_code::protocol_error);
  stream_record* s = streams_.find(h.stream);
  if (!s || s->state == stream_state::idle_prioritized) {
    if (!spend_control())
      return fail(error_code::enhance_your_calm);
    return {}; // closed: it may have been in flight (5.1)
  }
  if (inc == 0)
    return stream_fail(h.stream, error_code::protocol_error);
  s->send_window += inc;
  if (s->send_window > max_window)
    return stream_fail(h.stream, error_code::flow_control_error);
  line_up(*s);
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  return {};
}

event connection::priority_update_target(const frame_header& h, std::span<const std::byte> p,
                                         std::uint32_t& id) noexcept {
  if (cfg_->side == role::client || h.stream != 0)
    return fail(error_code::protocol_error); // RFC 9218 7.1
  if (p.size() < 4)
    return fail(error_code::frame_size_error);
  const std::uint32_t named = read_u32(p.data()) & 0x7fffffff;
  if (named == 0 || !peer_initiated(named))
    return fail(error_code::protocol_error); // 0, or a push stream (never promised)
  if (!spend_control())
    return fail(error_code::enhance_your_calm);
  id = named;
  return {};
}

event connection::on_priority_update(const frame_header& h, std::span<const std::byte> p) noexcept {
  std::uint32_t id = 0;
  if (event e = priority_update_target(h, p, id); id == 0)
    return e;
  const std::string_view v(reinterpret_cast<const char*>(p.data() + 4), p.size() - 4);
  if (stream_record* s = streams_.find(id)) {
    s->prio = parse_priority(v);
    line_up(*s);
    return {};
  }
  if (!idle(id))
    return {}; // closed: nothing left to schedule
  // Buffered for an idle stream, counted against the stream limit (RFC 9218 7.1).
  if (lines_[only_prioritized].size() >= only_prioritized_most)
    return {};
  stream_record* s = begin_stream(id);
  if (!s)
    return fail(error_code::protocol_error);
  s->state = stream_state::idle_prioritized;
  s->prio = parse_priority(v);
  enter_line(*s, only_prioritized, id);
  return {};
}

} // namespace vtr::http2
