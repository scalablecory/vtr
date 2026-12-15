// What an application includes to ask for the event log (decision 0108 item 25):
// `web::event_log` (and `web::event_log_at<level>`), a host option that
// `web::run<Api>(state..., web::event_log{})` takes among the state. The host then logs
// its events (the lease, the link, DNS answers, each request, TLS handshakes:
// <vtr/web_host/event_log.hpp>) to the sinks it chooses: the serial console and the
// display on the UEFI images, stderr on Linux (coloured on a terminal), a recording in the
// twin. Every host supplies its part in <vtr/web_host/host_log.hpp>, as it supplies
// <vtr/web/app.hpp>. An application that does not include this links no `log` code, and the
// host keeps its direct prints either way (the ready line and boot timing: tests read
// them).
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/host_log.hpp>
