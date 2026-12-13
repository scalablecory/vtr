// SNTP (RFC 4330 behaviour over the NTPv4 wire format of RFC 5905): the 48-byte header
// codec (packet.hpp), a client that measures a server's offset and delay (client.hpp), and
// a server that answers with rate limiting and kiss-o'-death (server.hpp). Generic over
// any io::datagram_socket (bound to port 123 for the server), any io::timer_service, and a
// TAI clock the composition provides; sans-I/O cores (judge_reply, responder::respond)
// carry the protocol, the coroutines only move datagrams. Neither sets a clock: the client
// reports samples for the composition to apply.
//
// This header includes those three SNTP headers; a composition that needs only one
// includes that one. The full NTP client (decision 0056: filter.hpp, select.hpp,
// discipline.hpp, engine.hpp and full_client.hpp) is not included: include
// full_client.hpp for it.
#pragma once

#include <vtr/ntp/client.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/ntp/server.hpp>
