// The zoned display (decision 0244): `web::zoned_display{config}`, a host option with which
// a host that draws its event log (web::event_log) on a display draws it as canvas's zoned
// sink instead of a text grid: a status bar, a waterfall of the last seconds with a lane per
// category, and zones of evolving lines, each operation live with an activity ring and then
// ended with a check or a cross (<vtr/canvas/zoned_sink.hpp>):
//
//   constexpr canvas::lane_spec lanes[] = {{.category = log::cat::http.id, ...}, ...};
//   constexpr canvas::zone_spec zones[] = {{"Web", 9}, {"Network", 6}};
//   web::run<Api>(..., web::event_log{}, web::zoned_display{{.lanes = lanes, .zones = zones}});
//
// The UEFI host draws it on the firmware's framebuffer (the images built with vtr_app's
// DISPLAY), its back buffer from the page heap (four bytes a pixel) and its paint task beside
// the log's drain; without a display, or with a screen under the sink's minimum, the console
// alone shows the log, as without the option, and the console says which (`display: WxH,
// zoned, scale S` or `display: none (why)`). The Linux and simulated hosts have no display:
// the option changes nothing there. The config's lanes and zones, and their names, are the
// application's static data: they must outlive the host. An application that does not
// include this header links none of canvas, and keeps the text grid.
#pragma once

#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The host option (the header comment): needs nothing of the stack.
struct zoned_display {
  static constexpr web_host::option_needs needs{};
  canvas::zoned_config config; // the lanes, zones and colours; its spans must outlive the host
};

} // namespace vtr::web

#include <vtr/web_host/host_zoned_display.hpp>
