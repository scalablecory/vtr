// hello-web's colours, for hello.cpp: the zoned display's lanes, zones and palette, and the
// dashboard's style sheet, both from one checked theme (colors.cpp, the only file that
// includes the theme library, whose checks run at compile time).
#pragma once

#include <string_view>
#include <vtr/canvas/zoned_sink.hpp>

namespace hello_web {

// The display (web::zoned_display): a lane per category the host logs (HTTP, TLS, DNS,
// DHCP, mDNS, NET, NTP) in the zones Web, Network and Time, in the theme's dark colours.
extern const vtr::canvas::zoned_config display_look;
// The dashboard's style sheet, served at /theme.css: the theme's properties, light and
// dark, then the page's rules, which use them.
extern const std::string_view theme_css;

} // namespace hello_web
