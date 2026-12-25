// The operation a handler's work belongs to (decision 0244 item 12): a handler that takes a
// `web::cause` parameter (by value) is given the id of the event log's operation that its
// request is, and passes it on to the work it starts (web::basic_fetcher::get), so a log
// draws that work under the request. Its id is 0 when there is none: a host without an event
// log, or a request the host does not log. A cause is a plain value: nothing ambient, and
// nothing a later request can change.
#pragma once

#include <cstdint>

namespace vtr::web {

// The operation that work is done for: an event log's operation id, 0 for none.
struct cause {
  std::uint32_t id = 0;
  friend constexpr bool operator==(cause, cause) noexcept = default;
};

// Where the router finds the cause of the request it calls a handler for: a state object the
// host binds when a route takes web::cause (binds_cause), set by the host's request wrapper
// for the one call of the router that binds the handler's parameters, and 0 between calls.
// A handler's parameter is a copy taken during that call, so it outlives the setting.
struct cause_source {
  cause current{}; // the request being routed; set and reset by the host around the call
};

} // namespace vtr::web
