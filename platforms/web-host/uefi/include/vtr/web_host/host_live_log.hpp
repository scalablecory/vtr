// web::live_log on the UEFI host (<vtr/web/live_log.hpp>, decision 0116 amendment A2): the
// option's part holds nothing; the event-log part (<vtr/web_host/host_log.hpp>) keeps the
// feed and its sink, and the service set (option_services, <vtr/web_host/uefi_services.hpp>)
// shows the feed on the host view.
#pragma once

#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// web::live_log's part: nothing of its own (the header comment).
template <class Context>
class option_part<web::live_log, Context> {
public:
  explicit option_part(const Context& /*context*/) noexcept {}
};

} // namespace vtr::web::uefi_host
