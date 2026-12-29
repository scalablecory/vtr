// hello_web_events: a test program of the web hosts' wiring that hello.cpp does not reach,
// built for Linux, simulated and UEFI hosts. It passes web::event_log and web::https
// (the web-app's public TEST credentials; never deploy them) and no web::ntp, and serves:
//
//   /             the greeting
//   /big          32 KiB of text, more than TCP sends before an acknowledgment
//   /fetch        an awaited route: the Date of upstream.test's answer, found by name
//                 through the host's fetcher (502 when the fetch fails)
//   /fetch/fail   an awaited route that throws once its fetch ends
//   /ticks        an events route (web::events): three events, then the stream's end
//   /log          the live log (web::live_log, a ring of 16 lines)
//
// So its twin (sim/events_twin_test.cpp) sees an awaited answer logged once with its status
// or its throw, an events route streamed through the host's logged handler and logged when
// its stream ends, the live log in order, past a stalled reader and freed when its client
// goes, the fetcher's DNS answers logged, and the TLS handshakes logged; and on
// Linux, without web::ntp, every response's Date is the realtime clock's, and a fetch goes
// over IPv4 though the name has an AAAA record (hello_web_events_linux). Built with
// HELLO_EVENTS_IPV6 (hello_web_events6, every host) it passes web::ipv6 too: its fetch asks
// AAAA and A and connects over IPv6, or over IPv4 when IPv6 refuses
// (hello_web_events6_linux, hello_web_events6_qemu). Built with HELLO_EVENTS_H2
// (hello_web_events_h2) it passes web::h2 and no web::h3: port 80 announces HTTP/2 by
// Alt-Svc and the HTTPS port nothing, and every refusal has the program's own form
// (web/refusals.hpp; hello_web_events_h2_twin). Built with HELLO_EVENTS_H3
// (hello_web_events_h3, simulated host only) it passes web::h3 and no web::ipv6: HTTP/3 on
// an IPv4-only UDP socket, whose peers' addresses are IPv4 (hello_web_events_h3_twin). Built with
// HELLO_EVENTS_UNCOVERED (hello_web_events_uncovered, Linux only) it passes
// web::mdns("uncovered"), a name the credentials' leaf does not cover, and the host panics
// at start (hello_web_uncovered_linux). It passes web::connection_limit, which the HTTPS
// server's connection budget reads.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web/log.hpp>
#ifdef HELLO_EVENTS_IPV6
#include <vtr/web/ipv6.hpp>
#endif
#ifdef HELLO_EVENTS_H2
#include <vtr/web/h2.hpp>
#include <vtr/web/refusals.hpp>
#endif
#ifdef HELLO_EVENTS_H3
#include <vtr/web/h3.hpp>
#endif
#ifdef HELLO_EVENTS_UNCOVERED
#include <vtr/web/mdns.hpp>
#endif

#include "../../web-app/test_credentials.hpp"

namespace web = vtr::web;

std::string_view hello() { return "Hello from vtr!\n"; }

// A body larger than TCP's first congestion window, so its last bytes wait for the client's
// acknowledgments (the twin's "a request ends when its response's last byte is sent").
constexpr std::size_t big_bytes = 32 * 1024;
constexpr auto big_body = [] {
  std::array<char, big_bytes> text{};
  text.fill('v');
  return text;
}();
std::string_view big() { return {big_body.data(), big_body.size()}; }

// The fetcher a handler names: with web::ipv6 web::fetcher6 (AAAA and A, either family),
// without it web::fetcher (the web-host README, "Fetching").
#ifdef HELLO_EVENTS_IPV6
using fetcher = web::fetcher6;
#else
using fetcher = web::fetcher;
#endif

// The upstream's Date: 502 when the fetch fails or the answer has none. The fetch is the
// request's child in the event log (`why`, the request's operation).
web::handler_task<web::result<std::string_view, web::status_of<502>>>
fetch(fetcher& net, web::arena& arena, vtr::io::cancel_token stop, web::cause why) {
  const auto got = co_await net.get("upstream.test", 80, "/", arena, stop, why);
  if (got.status == web::fetch_status::ok && !got.date.empty())
    co_return got.date;
  co_return web::status_of<502>{};
}

// Throws once its fetch ends, whatever the fetch gave.
web::handler_task<std::string_view> fetch_fail(fetcher& net, web::arena& arena,
                                               vtr::io::cancel_token stop) {
  (void)co_await net.get("upstream.test", 80, "/", arena, stop);
  vtr::raise<vtr::state_conflict>(vtr::errc::closed);
}

// Three events ("tick" 1 to 3), then the stream's end.
vtr::task<void> ticks(web::event_writer& events) {
  constexpr std::string_view counts[] = {"1", "2", "3"};
  for (const std::string_view count : counts)
    if (!co_await events.send({.data = count, .name = "tick"}))
      co_return;
}

#ifdef HELLO_EVENTS_H2
// What no handler answers, in one form.
struct own_refusals {
  std::string_view answer_refusal(const web::refused& why) const noexcept {
    return why.status == 404 ? "ours: not here" : why.status == 503 ? "ours: full" : "ours: no";
  }
};
#endif

using api = web::routes<web::get<"/", hello>, web::get<"/big", big>, web::get<"/fetch", fetch>,
                        web::get<"/fetch/fail", fetch_fail>, web::events<"/ticks", ticks>,
                        web::events<"/log", web::log_stream>>;

// The live log's ring: small, so a stream falls behind a burst of a few requests, but as
// large as one connection's records (its start and end, a fetching request's start, its
// fetch's and its lookup's starts and ends, the fetch's progress and the request's end),
// which one drain writes, and two such requests' lines.
constexpr web::live_log live{.records = 16};

int vtr::platform::app_main() noexcept {
  namespace credentials = web_app::credentials;
  // The chain the server sends, leaf first; it must outlive the server.
  static const std::span<const std::byte> chain[] = {
      std::as_bytes(std::span(credentials::leaf)),
      std::as_bytes(std::span(credentials::intermediate))};
  const std::span<const std::byte, 32> key =
      std::as_bytes(std::span<const std::uint8_t, 32>(credentials::key));
  // Eight connections over both ports, two kept for each (web_host::reserve_for): the
  // Linux test holds six plain ones and sees the seventh answered 503 while HTTPS still
  // serves (events_linux_test.py's LIMIT: change both).
  const web::connection_limit limit{8};
  // The UEFI console's queue: the QEMU test's burst is ten /log reads back to back, each
  // four console lines (its connection's and its request's starts and ends) within about
  // 5 ms, after the fetches' lines and before an HTTPS connection's. At 115,200 baud the
  // console sends a line of about 65 bytes in 6 ms, so it falls about 70 lines behind
  // there: twice the default (64 records, 12 KiB of the page heap) holds it with room.
  // Other hosts have no such queue and ignore it.
  const web::event_log events{.console_records = 128};
#if defined(HELLO_EVENTS_IPV6)
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)}, events, live,
                       web::ipv6{}, limit);
#elif defined(HELLO_EVENTS_H2)
  static const own_refusals refusals;
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)}, web::h2{},
                       events, live, limit, refusals);
#elif defined(HELLO_EVENTS_H3)
  // As few bytes of buffers as it takes: one handshake at a time.
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)},
                       web::h3{.buffer_bytes = web_host::h3_buffers::least}, events, live, limit);
#elif defined(HELLO_EVENTS_UNCOVERED)
  // A name the leaf (vtr.local alone) does not cover: the host panics at start.
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)},
                       web::mdns("uncovered"), events, live, limit);
#else
  return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)}, events, live,
                       limit);
#endif
}
