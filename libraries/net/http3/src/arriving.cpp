// server_connection (connection.hpp): the time in which a request has to arrive.
#include <vtr/http3/detail/stream_record.hpp>

namespace vtr::http3 {

late_sweep server_connection::expire_arriving(time::instant now,
                                              const arrival_limits& limits) noexcept {
  using record = stream_record;
  late_sweep sweep;
  for (record* s = streams_; s != nullptr && !closed_;) {
    record* const next = s->next;
    const bool head = s->at == record::phase::headers;
    if (s->kind != record::role::request || s->gone || s->claimed || s->pulled ||
        s->at >= record::phase::offered) {
      s = next; // whole, its handler's, or answered
      continue;
    }
    if (s->stall_until != time::instant{}) { // the client has not acknowledged our 100 (Continue)
      s->timed = record::arriving::untimed;  // expire_stalled has the field; the time begins then
      s = next;
      continue;
    }
    const auto part = head ? record::arriving::head : record::arriving::body;
    if (s->timed != part) {
      s->timed = part;
      s->arrives_until = now + (head ? limits.head : limits.body);
    }
    if (now >= s->arrives_until) {
      ++sweep.expired;
      abandon_reading(*s); // also a head that waits for QPACK's encoder stream
      if (!closed_)
        (void)answer_here(*s, 408);
    } else if (s->arrives_until < sweep.next) {
      sweep.next = s->arrives_until;
    }
    s = next;
  }
  return sweep;
}

} // namespace vtr::http3
