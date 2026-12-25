// web::zoned_display on the UEFI host (<vtr/web/zoned_display.hpp>): the option's part holds
// nothing; the event-log part (<vtr/web_host/host_log.hpp>) draws its display as the zoned
// sink, which this header gives it (display_of): the firmware's framebuffer
// (platform::display()), a back buffer of its size from the page heap, and canvas's paint
// task beside the log's drain, with the status bar the text grid's status line would show.
// Without a display, without room for the back buffer, or with a screen under
// canvas::zoned_sink's minimum, the console alone shows the log and says why.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/allocators/pages.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/text.hpp>
#include <vtr/platform/platform.hpp>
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
// sink's own (set_approximate_utc_offset), so one type serves both.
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
    const std::span<canvas::color> back(reinterpret_cast<canvas::color*>(memory->data()), pixels);
    sink_.emplace(canvas::surface(back, view->width, view->height, view->width), *view, config);
    // The layout's inputs, which tools/test-runner/screen_text.py's zoned_shape reads: the
    // lanes' count and the zones' weights.
    char weights[canvas::max_zones * 4 + 1] = {}; // "255:" each, and the end
    log::buffer_out text(std::span(weights, sizeof weights - 1));
    for (const canvas::zone_spec& zone : config.zones) {
      if (&zone != &config.zones.front())
        text.write(":");
      log::write_unsigned(text, zone.weight);
    }
    platform::print("display: %ux%u, zoned, scale %d, %u lanes, zones %s\n", view->width,
                    view->height, static_cast<int>(sink_->scale()),
                    static_cast<unsigned>(config.lanes.size()), weights);
    return &*sink_;
  }
  // Whether open found a display.
  [[nodiscard]] bool opened() const noexcept { return sink_.has_value(); }
  // The status bar's columns (with a display).
  [[nodiscard]] std::uint32_t columns() const noexcept { return sink_->status_columns(); }
  // The paint task over the sink (with a display), its status from `status`.
  template <class Status>
  vtr::task<void> paint(exec::executor& ex, Status& status, io::cancel_token stop) {
    return canvas::paint(*sink_, ex, status, stop);
  }

private:
  std::optional<canvas::zoned_sink> sink_; // the display's sink; open sets it
};

// With web::zoned_display, the event log's part draws the zoned screen.
template <class GridSink>
struct display_of<true, GridSink> {
  using sink_type = canvas::zoned_sink;
  using screen_type = zoned_screen;
};

} // namespace vtr::web::uefi_host
