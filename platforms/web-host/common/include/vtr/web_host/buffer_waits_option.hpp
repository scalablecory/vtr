// The host option `web::buffer_waits` (options.hpp, decision 0123), which
// <vtr/web/buffer_waits.hpp> declares for an application and each host's part for it
// includes.
#pragma once

#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/waiting_buffers.hpp>

namespace vtr::web {

// An application's request that an HTTP/1.1 connection, over HTTP or HTTPS, waits for its
// request and response buffers when memory is out, where the host would answer 503 or close
// at once (http/sources.hpp has each wait's deadline). Off by default, as each connection
// then costs more memory and a refusal takes a whole idle_timeout or write_timeout:
//
// - A wait that runs out closes the connection without a response, counted in the server's
//   `timeouts`, not `no_buffer`; its client may see a reset, its request being unread.
//   Meanwhile it holds a place under the connection limit.
// - Only a request or response buffer given back wakes a waiting connection. Pages that
//   anything else gives back do not: with no such buffer outstanding, a connection can wait
//   to its deadline although pages came back, and its client then sees a close where it
//   would have had a 503.
// - `write_timeout` is `body_timeout` longer than the host's own (waiting_config), so a
//   stalled upload still gets its 408.
// - An HTTP/2 connection (web::h2) keeps its own behaviour and timeouts: it tries again
//   every accept_backoff, without a source.
// - web::test_services keeps the host's ordinary pool, whose releases wake nobody.
//
// `Pages` is where the two pools take their slabs, by default the system pages; another is
// a budget for them, or a test's way to run them out. A copy of each is kept by the host.
template <alloc::allocator Pages = alloc::pages>
struct buffer_waits {
  // A host finds the option by this flag (web_host::buffer_waits_option).
  static constexpr bool waits_for_buffers = true;
  static constexpr web_host::option_needs needs{};
  using buffers_type = web_host::waiting_buffers<Pages>;
  Pages connection_pages{};
  Pages response_pages{};
};

} // namespace vtr::web
