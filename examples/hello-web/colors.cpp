// hello-web's theme (colors.hpp): one theme from the dashboard's green, checked when this
// file compiles. The display takes its dark colours; the dashboard, through /theme.css, its
// light and dark ones, so the screen and the browser show the same colours.
#include "colors.hpp"

#include <array>
#include <cstddef>
#include <vtr/log/record.hpp>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
namespace canvas = vtr::canvas;
namespace cat = vtr::log::cat;
using namespace theme::roles;

namespace {
// The display's own roles: a lane's track, the band of a live line, and a colour per lane,
// of equal rank, kept clear of the statuses (a check, a cross and "unknown" mean those) and
// readable as marks on the zones' surface; each lane has its name beside it as well. The
// lanes' lightness is staggered (`distinct`): one lightness cannot keep eight hues apart to
// protan, deutan and tritan vision, and `least_apart` makes the check assert that each two
// are that far apart in Oklab to every vision, not only remark when they are not.
constexpr theme::role track{"track"}, live_row{"live-row"};
constexpr theme::role_set lane{"lane", 8};

constexpr auto look = theme::from(0x17816f)
                          .add(track, theme::mix(surface, text, 0.08).carries(text_soft))
                          .add(live_row, theme::mix(surface, accent, 0.12).carries(text))
                          .add(lane, theme::distinct({.least_apart = 0.03})
                                         .clear_of({danger, warning, success, info})
                                         .readable_on(surface, theme::for_marks));
constexpr theme::checked<look> colors;

consteval canvas::color dark(const theme::role& who) { return colors[who][theme::dark].code; }

// The categories of the OTHER lane, each its bars in its own colour of lane's members and its
// lines in its own zone: DNS, DHCP and mDNS in Network, NTP in Time, and the boot's steps (the
// host's, with the zoned display: host_log.hpp), whose lines are the Web zone's first screen
// until the first requests take their place.
constexpr canvas::lane_category other[] = {
    {.category = cat::dns.id, .name = "DNS", .ink = dark(lane[2]), .zone = 1},
    {.category = cat::dhcp.id, .name = "DHCP", .ink = dark(lane[3]), .zone = 1},
    {.category = cat::mdns.id, .name = "mDNS", .ink = dark(lane[4]), .zone = 1},
    {.category = cat::ntp.id, .name = "NTP", .ink = dark(lane[6]), .zone = 2},
    {.category = cat::boot.id, .name = "BOOT", .ink = dark(lane[7]), .zone = 0},
};
// The waterfall's four lanes: HTTP and TLS (Web), NET (Network), and OTHER, whose name takes
// the soft text colour, its bars their own.
constexpr canvas::lane_spec lanes[] = {
    {.category = cat::http.id, .name = "HTTP", .ink = dark(lane[0]), .zone = 0, .served = true},
    {.category = cat::tls.id, .name = "TLS", .ink = dark(lane[1]), .zone = 0},
    {.category = cat::net.id, .name = "NET", .ink = dark(lane[5]), .zone = 1},
    {.name = "OTHER", .ink = dark(text_soft), .categories = other},
};
// Network and Time side by side under Web, sharing the height they would split one above
// the other.
constexpr canvas::zone_spec zones[] = {
    {"Web", 9}, {"Network", 9}, {.name = "Time", .beside = true}};

// The page's rules (dashboard.html's layout), on the theme's properties.
constexpr std::string_view page_rules =
    "*{box-sizing:border-box}body{margin:0;background:var(--ground);color:var(--text);"
    "font:13px system-ui,sans-serif}"
    "header,main{max-width:1120px;margin:auto;padding:24px 32px}"
    "header{display:flex;align-items:center;gap:12px;border-bottom:1px solid var(--border)}"
    "header b{background:var(--accent);color:var(--on-accent);padding:8px 12px;"
    "border-radius:10px;font-size:19px}"
    "header span,p,label,figcaption,#s .profile{color:var(--text-soft)}"
    "label{font-size:10px;letter-spacing:1.5px;text-transform:uppercase}"
    "h1{font-size:30px;letter-spacing:-1px;margin:3px 0 8px}"
    "h2{font-size:15px;margin:0 0 18px;font-weight:600}p{margin:0 0 24px}"
    "section{background:var(--surface);border:1px solid var(--border);border-radius:14px;"
    "padding:24px;margin-bottom:16px;overflow:auto}"
    "h2 em{font:10px monospace;color:var(--text-faint);margin-right:12px}"
    "#clock{background:var(--accent);color:var(--on-accent);border:0}"
    "#clock h2,#q{color:var(--on-accent);opacity:.8}#q{float:right;font:11px monospace}"
    "#c{font:clamp(18px,3.5vw,38px) monospace;letter-spacing:-1px;margin:20px 0 28px;"
    "white-space:nowrap}"
    "table{border-collapse:collapse;width:100%}"
    "td,th{text-align:right;padding:12px 10px;white-space:nowrap}"
    "th{font-size:10px;font-weight:500;color:var(--text-soft);text-transform:uppercase;"
    "letter-spacing:.7px;border-bottom:1px solid var(--border)}"
    "td{font:11px monospace;border-bottom:1px solid var(--border)}"
    "td:first-child,th:first-child{text-align:left;padding-left:0}"
    "#v th{color:var(--on-accent);opacity:.7;border:0;padding:0 12px 9px 0;text-align:left}"
    "#v td{font-size:15px;border:0;padding:0 12px 0 0;text-align:left}"
    "#t,#u{font:11px monospace;color:var(--text-soft);margin:-8px 0 18px}"
    ".charts{display:flex;gap:24px}.charts figure{margin:0;min-width:0;flex:1}"
    "figcaption{font-size:11px;margin:0 0 10px}svg{width:100%;height:auto}"
    "text{font:10px monospace;fill:var(--text-soft)}"
    "#m td{white-space:normal;line-height:1.9;text-align:left}"
    "#m td:first-child{width:90px;color:var(--accent-text)}"
    "#l{max-height:180px;overflow:auto;margin:0;font:11px/1.9 monospace;color:var(--text-soft)}"
    ".stale{opacity:.45}#s .profile{white-space:normal;line-height:1.8;text-align:left}"
    "#wc{width:100%;height:auto}.zones{display:grid;grid-template-columns:1fr 1fr;gap:12px}"
    ".zones pre{margin:0;font:11px/1.8 monospace;overflow:hidden;color:var(--text-soft)}"
    "#z0{grid-column:1/3}"
    "@media(max-width:600px){header,main{padding:20px 16px}section{padding:18px}"
    ".charts{flex-direction:column}#v td{font-size:11px}#v th{font-size:8px}}";

// The properties the page uses, and only those: log.js colours a line's level and its
// operation's end with the statuses' text colours.
constexpr std::string_view properties =
    theme::css_sheet<colors, ground, surface, border, text, text_soft, text_faint, accent,
                     on_accent, accent_text, second, info_text, success_text, warning_text,
                     danger_text, track, lane>;

constexpr auto sheet = [] {
  std::array<char, properties.size() + 1 + page_rules.size()> out{};
  std::size_t at = 0;
  for (const char c : properties)
    out[at++] = c;
  out[at++] = '\n';
  for (const char c : page_rules)
    out[at++] = c;
  return out;
}();
} // namespace

namespace hello_web {

constexpr canvas::zoned_config display_look{
    .lanes = lanes,
    .zones = zones,
    .palette = {.ground = dark(ground),
                .bar = dark(raised),
                .panel = dark(surface),
                .track = dark(track),
                .live_row = dark(live_row),
                .border = dark(border),
                .text = dark(text),
                .text_soft = dark(text_soft),
                .text_faint = dark(text_faint),
                .success = dark(success),
                .danger = dark(danger),
                .danger_text = dark(danger_text),
                .warning = dark(warning)},
    .scan_code = true, // a QR code of the image's address in the Time zone's corner
    .chain = true,     // the newest request's chain marked
    // The newest page's own requests marked "you": the tag dashboard.html adds to each.
    .visitor_key = "you=",
    .visitor_stream = "/log?",
};
constexpr std::string_view theme_css{sheet.data(), sheet.size()};
static_assert(theme_css.size() <= 3584, "/theme.css: at most 3,584 bytes (decision 0116)");

} // namespace hello_web
