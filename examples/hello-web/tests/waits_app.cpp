// hello_web_waits: a test program whose connections wait for their HTTP buffers
// (web::buffer_waits, decision 0123), built for Linux, simulated and UEFI hosts. Its two
// pools have small budgets (waits_pages.hpp), so its clients run them out: a connection
// holds a request buffer from its start, and a POST whose body has not all come holds a
// response buffer. It serves:
//
//   GET /         the greeting
//   POST /notes   a JSON body, pulled by the handler: "noted"
//   GET /ticks    an events route (web::events): three events, then the stream's end
//   GET /metrics  the host's counters: a wait that ran out is in `timeouts`, none in
//                 `no_buffer`
//
// over HTTP and HTTPS (the web-app's public TEST credentials; never deploy them), with
// HTTP/2 beside HTTP/1.1, whose connections do not wait. Built with HELLO_WAITS_PLAIN
// (hello_web_waits_plain) it serves HTTP alone, which each host does without its HTTPS part.
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/web/buffer_waits.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/metrics.hpp>
#ifndef HELLO_WAITS_PLAIN
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>

#include "../../web-app/test_credentials.hpp"
#endif
#include "waits_pages.hpp"

namespace web = vtr::web;

struct note {
  std::uint32_t id;
  static constexpr auto json = vtr::json::fields("id", &note::id);
};

std::string_view hello() { return "Hello from vtr!\n"; }

std::string_view take(note /*posted*/) { return "noted\n"; }

vtr::task<void> ticks(web::event_writer& events) {
  constexpr std::string_view counts[] = {"1", "2", "3"};
  for (const std::string_view count : counts)
    if (!co_await events.send({.data = count, .name = "tick"}))
      co_return;
}

using api = web::routes<web::get<"/", hello>, web::post<"/notes", take>,
                        web::events<"/ticks", ticks>, web::get<"/metrics", web::metrics_json>>;

int vtr::platform::app_main() noexcept {
  const web::buffer_waits waits{.connection_pages = waits_app::counted_pages{&waits_app::requests},
                                .response_pages = waits_app::counted_pages{&waits_app::responses}};
  // More than the buffers of either pool, so what runs out is a pool.
  const web::connection_limit limit{24};
#ifdef HELLO_WAITS_PLAIN
  return web::run<api>(waits, web::metrics{}, limit);
#else
  namespace credentials = web_app::credentials;
  // The chain the server sends, leaf first; it must outlive the server.
  static const std::span<const std::byte> chain[] = {
      std::as_bytes(std::span(credentials::leaf)),
      std::as_bytes(std::span(credentials::intermediate))};
  const std::span<const std::byte, 32> key =
      std::as_bytes(std::span<const std::uint8_t, 32>(credentials::key));
  return web::run<api>(waits, web::https{.credentials = web::tls_credentials(chain, key)},
                       web::h2{}, web::metrics{}, limit);
#endif
}
