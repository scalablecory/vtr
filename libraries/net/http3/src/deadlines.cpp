// server_connection (connection.hpp): the time in which a request has to arrive, and that in which
// its response has to move.
#include <vtr/http3/detail/stream_record.hpp>

namespace vtr::http3 {

void server_connection::put(stream_record& s, timing list) noexcept {
  if (s.timed != timing::untimed)
    intrusive_list<stream_record, detail::timed_hook>::erase(s);
  s.timed = list;
  if (list != timing::untimed)
    timed_[static_cast<std::size_t>(list)].push_back(s);
}

void server_connection::arrives(stream_record& s) noexcept {
  if (s.timed != timing::moved && s.timed != timing::unmoved)
    put(s, timing::arriving);
}

void server_connection::moved(stream_record& s) noexcept {
  if (stall_watched_ && s.kind == stream_record::role::request && !s.gone)
    put(s, timing::moved);
}

stall_sweep server_connection::expire_stalled(time::instant now, time::duration limit) noexcept {
  stall_sweep sweep;
  if (closed_)
    return sweep;
  if (!stall_watched_) {
    stall_watched_ = true;
    quic_->tell_acknowledged();
    streams_.for_each([this](stream_record& s) { moved(s); });
  }
  auto& changed = timed_[static_cast<std::size_t>(timing::moved)];
  while (!changed.empty()) {
    stream_record& s = changed.front();
    if (!s.gone && (!s.out.empty() || quic_->unacknowledged(s.id) != 0)) {
      s.until = now + limit;
      put(s, timing::unmoved);
      continue;
    }
    put(s, timing::untimed); // nothing waits on QUIC or the peer
    if (s.arriving())
      arrives(s); // it was our 100 (Continue) that did
    else if (!s.gone)
      maybe_retire(s); // kept for its acknowledgment, which came
  }
  auto& waiting = timed_[static_cast<std::size_t>(timing::unmoved)];
  while (!waiting.empty()) {
    stream_record& s = waiting.front();
    if (!s.gone && now < s.until) {
      sweep.next = s.until;
      break;
    }
    put(s, timing::untimed);
    if (s.gone)
      continue;
    ++sweep.expired;
    if (s.claimed) { // the caller's still: reset, kept until release()
      s.stalled = true;
      drop_claimed(s);
    } else {
      (void)quic_->reset_stream(s.id, code(error_code::request_cancelled));
      remove(&s);
    }
  }
  return sweep;
}

late_sweep server_connection::expire_arriving(time::instant now,
                                              const arrival_limits& limits) noexcept {
  late_sweep sweep;
  auto& next = timed_[static_cast<std::size_t>(timing::arriving)];
  while (!next.empty()) {
    stream_record& s = next.front();
    const bool head = s.at == stream_record::phase::headers;
    s.until = now + (head ? limits.head : limits.body);
    put(s, !s.arriving() ? timing::untimed : head ? timing::head : timing::body);
  }
  for (const timing part : {timing::head, timing::body}) {
    auto& waiting = timed_[static_cast<std::size_t>(part)];
    while (!waiting.empty() && !closed_) {
      stream_record& s = waiting.front();
      if (s.arriving() && now < s.until) {
        sweep.next = std::min(sweep.next, s.until);
        break;
      }
      put(s, timing::untimed);
      if (!s.arriving())
        continue; // whole, its handler's, or answered
      ++sweep.expired;
      abandon_reading(s); // also a head that waits for QPACK's encoder stream
      if (!closed_)
        (void)answer_here(s, 408);
    }
  }
  return sweep;
}

} // namespace vtr::http3
