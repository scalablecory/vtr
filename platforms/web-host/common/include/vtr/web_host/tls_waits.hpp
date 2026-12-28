// What an HTTPS connection's reads wait on, in the event log (decision 0244 amendment A4,
// tls::read_wait): https_server's run_tls hands each wait that delivery.hpp's tls_pump_marks
// tells to these, by argument-dependent lookup on the host's events (event_log.hpp's
// host_events, which includes this header). The handshake's operation waits for the client's
// flights until the handshake's deadline; the connection's waits for the rest of a TLS record,
// and that wait's end is a record of its own, since the connection's next record may be long
// in coming. Both are wait asides: /log and the display show them, the console does not.
#pragma once

#include <vtr/log/logger.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/delivery.hpp>

namespace vtr::web_host {

// The handshake `op` waits for the client's flights until `until`, the handshake's deadline
// on the events' clock.
template <class Events, class HandshakeOp>
void tls_flight_waiting(Events& /*events*/, HandshakeOp& op, time::instant until) noexcept {
  op.template wait<"client's flight">(until);
}

// `conn`'s operation waits for the rest of a TLS record or, with `over`, no longer does.
template <class Events>
void tls_record_waiting(Events& events, connection_watch& conn, bool over) noexcept {
  auto op = events.template resumed<log::cat::net>(conn.op);
  if (over)
    op.waited();
  else
    op.template wait<"rest of a TLS record">();
  conn.op = Events::parts_of(op);
}

} // namespace vtr::web_host
