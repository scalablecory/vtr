// web::zoned_display on the UEFI host (<vtr/web/zoned_display.hpp>): the option's part holds
// nothing; the event-log part (<vtr/web_host/host_log.hpp>) draws its display as the zoned
// sink, which this header gives it (display_of): the firmware's framebuffer
// (platform::display()), a back buffer of its size and the sink itself from the page heap,
// taken when the display opens, and canvas's paint
// task beside the log's drain, with the status bar the text grid's status line would show,
// and the core's busy share beside the counts (<vtr/web_host/busy_meter.hpp>: the option
// makes the run loop time its idle waits).
// Without a display, without room for the back buffer, or with a screen under
// canvas::zoned_sink's minimum, the console alone shows the log and says why.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/allocators/pages.hpp>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/io/address.hpp>
#include <vtr/log/text.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/qr/qr.hpp>
#include <vtr/web_host/busy_meter.hpp>
#include <vtr/web_host/host_log.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// web::zoned_display's part: nothing of its own (the header comment).
template <class Context>
class option_part<web::zoned_display, Context> {
public:
  explicit option_part(const Context& /*context*/) noexcept {}
};

// The display drawn as the zoned sink over the firmware's framebuffer; open sets it, once,
// while the event log's part is built. The RTC's mark (`~` before a UTC time) is the
// sink's own (set_approximate_utc_offset), so one type serves both. `V6` (web::ipv6): the
// scan code holds the IPv6 address when there is no IPv4 one (show_code).
template <bool V6>
class zoned_screen {
public:
  using sink_type = canvas::zoned_sink;

  // The sink over the firmware's framebuffer with the option's config, or null (the console
  // says which).
  template <class Context>
  sink_type* open(const Context& context) noexcept {
    const auto view = platform::display();
    if (!view) {
      platform::print("display: none (%s)\n", uefi::describe(view.error()));
      return nullptr;
    }
    const canvas::zoned_config& config = context.template option<web::zoned_display>().config;
    if (view->width < sink_type::min_width || view->height < sink_type::min_height ||
        view->width > canvas::surface::max_side || view->height > canvas::surface::max_side ||
        !config.valid()) {
      platform::print("display: %ux%u, no zoned display (the screen's size, or the config)\n",
                      view->width, view->height);
      return nullptr;
    }
    const std::size_t pixels = std::size_t{view->width} * view->height;
    auto memory =
        alloc::pages_provider::allocate(pixels * sizeof(canvas::color), alignof(canvas::color));
    if (!memory) {
      platform::print("display: %ux%u, no zoned display (no memory for its back buffer)\n",
                      view->width, view->height);
      return nullptr;
    }
    auto room = alloc::pages_provider::allocate(sizeof(sink_type), alignof(sink_type));
    if (!room) {
      alloc::pages_provider::deallocate(*memory, alignof(canvas::color));
      platform::print("display: %ux%u, no zoned display (no memory for its sink)\n", view->width,
                      view->height);
      return nullptr;
    }
    back_ = *memory;
    sink_room_ = *room;
    const std::span<canvas::color> back(reinterpret_cast<canvas::color*>(memory->data()), pixels);
    sink_ = ::new (static_cast<void*>(room->data()))
        sink_type(canvas::surface(back, view->width, view->height, view->width), *view, config);
    sink_->scan_code(&corner_); // with the config's scan_code, the corner show_code fills
    // The layout's inputs, which tools/test-runner/screen_text.py's zoned_shape reads: the
    // lanes' count and the zones' weights, a zone beside the one before it after "|"
    // instead of ":".
    char weights[canvas::max_zones * 4 + 1] = {}; // "255:" each, and the end
    log::buffer_out text(std::span(weights, sizeof weights - 1));
    for (const canvas::zone_spec& zone : config.zones) {
      if (&zone != &config.zones.front())
        text.write(zone.beside ? "|" : ":");
      log::write_unsigned(text, zone.weight);
    }
    // With scan_code, the code's corner too: its width at scale 1, which the tracks stop
    // short of (screen_text.py's read_waterfall reads it).
    platform::print("display: %ux%u, zoned, scale %d, %u lanes, zones %s%s\n", view->width,
                    view->height, static_cast<int>(sink_->scale()),
                    static_cast<unsigned>(config.lanes.size()), weights,
                    config.scan_code ? code_corner : "");
    return sink_;
  }
  zoned_screen() noexcept = default;
  zoned_screen(const zoned_screen&) = delete;
  zoned_screen& operator=(const zoned_screen&) = delete;
  // Ends the sink and gives its pages and the back buffer's back.
  ~zoned_screen() {
    if (sink_ == nullptr)
      return;
    sink_->~sink_type();
    alloc::pages_provider::deallocate(sink_room_, alignof(sink_type));
    alloc::pages_provider::deallocate(back_, alignof(canvas::color));
  }
  // Whether open found a display.
  [[nodiscard]] bool opened() const noexcept { return sink_ != nullptr; }
  // The paint task's counters (/metrics' display), or null without a display.
  [[nodiscard]] const canvas::zoned_stats* stats() const noexcept {
    return sink_ != nullptr ? &sink_->stats() : nullptr;
  }
  // The columns to format the status line in (with a display): the bar's, and room for the
  // requests' count, which without_requests then takes out.
  [[nodiscard]] std::uint32_t columns() const noexcept {
    return sink_->status_columns() + static_cast<std::uint32_t>(requests_columns);
  }
  // `line` (web_host::format_status's text) without its "  requests N": the bar's right
  // side counts what was served and what is in flight, as the zones show them, so a second
  // count beside them, kept otherwise, would disagree with it.
  [[nodiscard]] static std::string_view without_requests(std::span<char> line,
                                                         std::size_t used) noexcept {
    constexpr std::string_view lead = "  requests ";
    const std::string_view text(line.data(), used);
    const std::size_t at = text.find(lead);
    if (at == std::string_view::npos)
      return text;
    std::size_t end = at + lead.size();
    while (end < used && line[end] >= '0' && line[end] <= '9')
      ++end;
    for (std::size_t from = end; from < used; ++from)
      line[at + from - end] = line[from];
    return {line.data(), used - (end - at)};
  }
  // Gives the sink the core's busy share since the last call, when the host measures it.
  void show_busy(time::instant now) noexcept {
    if (const std::optional<std::uint8_t> share = busy_.read(web_host::host_busy_meter(), now))
      sink_->busy(*share);
  }
  // With the config's scan_code: where the name mDNS answers now comes from (the set,
  // once every part is built; without web::mdns, none, and the caption is empty).
  void name_from(const char* (*name)(const void*), const void* from) noexcept {
    name_ = name;
    name_from_ = from;
  }
  // Gives the sink's corner the scan code of `http://` and `address`, the interface's IPv4
  // one; with web::ipv6, when that is none or a link-local one (169.254/16, web::link_local's
  // when no lease came), of `http://[` and `global` (the view's global: never link-local)
  // `]/` when there is one; none without either. Encoded again when an address changed, and
  // under it the name mDNS answers with ".local". Called with the status, each second; the
  // sink draws only what changed.
  void show_code(io::ipv4_address address, const io::ipv6_address& global) noexcept {
    if constexpr (!V6)
      (void)global;
    if (address != code_address_ || code6_ != global || first_) {
      first_ = false;
      code_address_ = address;
      code_.reset();
      if constexpr (V6)
        code6_ = global;
      constexpr std::uint32_t link_local = 0xa9fe; // 169.254/16 (RFC 3927)
      const bool leased = address != io::ipv4_address{} && (address.value >> 16) != link_local;
      const bool six = V6 && !leased && global != io::ipv6_address{};
      if (address != io::ipv4_address{} && !six) {
        char url[32] = "http://"; // and "255.255.255.255", 15 characters at most
        const std::size_t used = 7 + io::format(address, url + 7);
        // Every such URL fits version 2 at M (22 bytes of its 26): the size the layout's
        // corner holds.
        code_ = qr::encode<bound>(std::string_view(url, used),
                                  {.min_version = canvas::scan_base_version});
      } else if constexpr (V6) {
        if (six) {
          // "http://[", 39 characters at most and "]/": 49 bytes, which version 3 holds at L
          // (53), the one size of an IPv6 code: the corner grows to it while it is shown.
          char url[64] = "http://[";
          std::size_t used = 8 + io::format(global, url + 8);
          url[used++] = ']';
          url[used++] = '/';
          code_ = qr::encode<bound>(std::string_view(url, used),
                                    {.level = qr::ecc::low, .min_version = bound});
        }
      }
      corner_.code(code_ ? code_->view() : qr::modules{});
    }
    char caption[canvas::code_caption_bytes];
    log::buffer_out text(caption);
    if (name_ != nullptr) {
      text.write(name_(name_from_));
      text.write(".local");
    }
    corner_.caption(text.text());
  }
  // The paint task over the sink (with a display), its status from `status`.
  template <class Status>
  vtr::task<void> paint(exec::executor& ex, Status& status, io::cancel_token stop) {
    return canvas::paint(*sink_, ex, status, stop);
  }

private:
  // The display line's end with scan_code: ", code " and canvas::layout::code_width.
  static constexpr const char* code_corner = ", code 160";
  static_assert(canvas::layout::code_width == 160, "the display line names the corner's width");
  // "  requests " and up to ten digits.
  static constexpr std::size_t requests_columns = 21;
  // The display's sink, built by open in pages of its own (its rows and lines are tens of
  // kilobytes, which an image without a display would otherwise hold in .bss); null until.
  sink_type* sink_ = nullptr;
  std::span<std::byte> sink_room_; // the sink's pages, while sink_ is set
  std::span<std::byte> back_;      // the back buffer's pages, likewise
  web_host::busy_share busy_;      // the busy share's last reading (show_busy)
  // The largest code: version 3 for an IPv6 one with web::ipv6, else 2.
  static constexpr int bound = V6 ? canvas::scan_max_version : canvas::scan_base_version;
  struct no_code6 {
    constexpr bool operator!=(const io::ipv6_address&) const noexcept { return false; }
    constexpr no_code6& operator=(const io::ipv6_address&) noexcept { return *this; }
  };
  // With scan_code: the addresses the code holds and the code (none without an address),
  // set by show_code (first_: not yet set), which gives the corner its modules; the name's
  // source, set once by name_from. The corner outlives the sink, which holds it.
  io::ipv4_address code_address_{};
  [[no_unique_address]] std::conditional_t<V6, io::ipv6_address, no_code6> code6_{};
  bool first_ = true;
  std::optional<qr::symbol<bound>> code_;
  canvas::scan_corner corner_;
  const char* (*name_)(const void*) = nullptr;
  const void* name_from_ = nullptr;
};

// With web::zoned_display, the event log's part draws the zoned screen.
template <class GridSink, bool V6>
struct display_of<true, GridSink, V6> {
  using sink_type = canvas::zoned_sink;
  using screen_type = zoned_screen<V6>;
};

} // namespace vtr::web::uefi_host
