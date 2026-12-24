// What a handler reads of the host (decision 0116 amendment A1): `web::host_view`, a state
// object the application binds into its router after its own state and the clock, only when
// the host options have web::stability, web::metrics or web::live_log (web_host::view_for).
// It holds two hooks, each a function and the context it reads, which the host sets once its
// parts are built: the NTP service's stability record (web::stability,
// <vtr/web/stability.hpp>) and the host's counters (web::metrics, <vtr/web/metrics.hpp>);
// and the live log's feed (web::live_log, <vtr/web/live_log.hpp>, amendment A2). A hook the
// host did not set answers false and leaves `out` unchanged, so a handler of an option the
// application did not pass answers 404; a feed it did not set is null. An application with
// none of the options binds no view: none of this is in its program.
#pragma once

#include <type_traits>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

struct clock_stability; // <vtr/web/stability.hpp>
struct server_metrics;  // <vtr/web/metrics.hpp>
class log_feed;         // <vtr/web/live_log.hpp>
struct stability;       // the host options, by the same headers
struct metrics;
struct live_log;

// The host's hooks a handler reads (the header comment). Neither copied nor moved: the
// router refers to it.
class host_view {
public:
  template <class T>
  using fill_fn = void (*)(const void* ctx, T& out) noexcept;

  host_view() noexcept = default;
  host_view(const host_view&) = delete;
  host_view& operator=(const host_view&) = delete;

  // The clock's stability record into `out`; false, `out` unchanged, without web::stability.
  bool stability(clock_stability& out) const noexcept {
    if (stability_ == nullptr)
      return false;
    stability_(stability_ctx_, out);
    return true;
  }
  // The host's counters into `out`; false, `out` unchanged, without web::metrics.
  bool metrics(server_metrics& out) const noexcept {
    if (metrics_ == nullptr)
      return false;
    metrics_(metrics_ctx_, out);
    return true;
  }

  // For the host only, once its parts are built: `fill` called with `ctx`, which must
  // outlive the view.
  void show_stability(fill_fn<clock_stability> fill, const void* ctx) noexcept {
    stability_ = fill;
    stability_ctx_ = ctx;
  }
  void show_metrics(fill_fn<server_metrics> fill, const void* ctx) noexcept {
    metrics_ = fill;
    metrics_ctx_ = ctx;
  }
  // `feed` (the event-log part's) must outlive the view.
  void show_live_log(log_feed& feed) noexcept { feed_ = &feed; }

  // The live log's feed; null without web::live_log.
  [[nodiscard]] log_feed* live_log() const noexcept { return feed_; }

private:
  // Each hook and its context: null until the host sets them (show_*), set at most once.
  fill_fn<clock_stability> stability_ = nullptr;
  const void* stability_ctx_ = nullptr;
  fill_fn<server_metrics> metrics_ = nullptr;
  const void* metrics_ctx_ = nullptr;
  log_feed* feed_ = nullptr; // the live log's; set by show_live_log
};

} // namespace vtr::web

namespace vtr::alloc {
struct pages; // <vtr/allocators/pages.hpp>
} // namespace vtr::alloc

namespace vtr::web_host {

// The pools a host with web::metrics lists (<vtr/web_host/memory_gauges.hpp>, which
// <vtr/web/metrics.hpp> includes): named here for the hosts' sets, which hold one only with
// the option. The alias is also declared there.
template <class Pages>
class basic_pool_registry;
using pool_registry = basic_pool_registry<alloc::pages>;

// No host view: the application passed none of web::stability, web::metrics and
// web::live_log.
struct no_view {};

// The view an application with host options `Options...` binds (the header comment).
template <class... Options>
using view_for = std::conditional_t<has_option<web::stability, Options...> ||
                                        has_option<web::metrics, Options...> ||
                                        has_option<web::live_log, Options...>,
                                    web::host_view, no_view>;

} // namespace vtr::web_host
