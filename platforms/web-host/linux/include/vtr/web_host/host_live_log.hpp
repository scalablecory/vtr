// web::live_log on the Linux host (<vtr/web/live_log.hpp>, decision 0116 amendment A2): the
// event-log part (<vtr/web_host/host_log.hpp>, linux_host::log_part) keeps the feed and its
// sink, and the run (<vtr/web/app.hpp>) shows the feed on the host view. No part of its own.
#pragma once

#include <vtr/web/app.hpp>
