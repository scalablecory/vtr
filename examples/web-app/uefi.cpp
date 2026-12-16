// Composition root: the bootable UEFI images, the web app on the UEFI web host
// (platforms/web-host/uefi) with host options (decision 0104): the host's service set
// (<vtr/web_host/uefi_services.hpp>) brings the machine up, serves the app's handler on
// port 80, answers mDNS for vtr.local and prints the ready line once the name is announced
// (web::mdns), and by macro serves the test services (web::test_services: TCP discard and
// chargen) or HTTPS on 443 (web::https). This file is the app's own part: its routes behind
// `front` (the greeting, and /stats in the test images), its counters, the 30 s counter
// dump, and the NIC's counters.
//
// The NIC is the host's template parameter, chosen here at compile time (decision 0060):
// virtio-net by default, x86-64 (x86_64-uefi) or AArch64 (aarch64-uefi); QEMU q35's Intel
// 82574L with VTR_WEB_APP_NIC_E1000E or 82576 with VTR_WEB_APP_NIC_IGB (x86-64 only). An
// image holds its own NIC's driver alone (the footprint gates check it).
//
// The TLS images (VTR_WEB_APP_TLS) also serve HTTPS on port 443. Their credentials are
// compiled in from the header VTR_WEB_APP_TLS_CREDENTIALS names (no default: without it the
// image does not compile); the host instantiates the DRBG from RDSEED/RDRAND (RNDR on
// AArch64), and refuses a leaf that does not cover vtr.local. The test image
// (web_app_uefi_tls_test, VTR_WEB_APP_TLS_TEST) has the test credentials and /stats; a
// shipped one (web_app_uefi_tls) refuses the test credentials at compile time
// (credentials_check.hpp) and serves no /stats; it takes throwaway credentials only when the
// build asked for them (VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, credentials.cmake), and says
// so at boot.
#include "app.hpp"
#include "report_net.hpp"

// The host's parts for the options, not <vtr/web/mdns.hpp> and the like: those bring in
// web::run, which is on virtio-net, and this file names its NIC.
#include <vtr/web_host/host_mdns.hpp>
#ifdef VTR_WEB_APP_TEST_SERVICES
#include <vtr/web_host/host_test_services.hpp>
#endif
#ifdef VTR_WEB_APP_TLS
#ifndef VTR_WEB_APP_TLS_CREDENTIALS
#error "a TLS image names its credentials header with VTR_WEB_APP_TLS_CREDENTIALS (no default)"
#endif
#include VTR_WEB_APP_TLS_CREDENTIALS

#include "credentials_check.hpp"

#include <vtr/web_host/host_https.hpp>
#endif

#include <vtr/telemetry/counters.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>
#if defined(VTR_WEB_APP_NIC_E1000E) && defined(VTR_WEB_APP_NIC_IGB)
#error "an image has one NIC: VTR_WEB_APP_NIC_E1000E or VTR_WEB_APP_NIC_IGB, not both"
#elif defined(VTR_WEB_APP_NIC_E1000E) || defined(VTR_WEB_APP_NIC_IGB)
#include <vtr/web_host/intel_nic.hpp>
#else
#include <vtr/web_host/virtio_nic.hpp>
#endif

using namespace vtr;
namespace host = vtr::web::uefi_host;

namespace {

// The image's NIC, its name in the greeting, and its counters in the dump and /stats.
#if defined(VTR_WEB_APP_NIC_E1000E) || defined(VTR_WEB_APP_NIC_IGB)
#ifdef VTR_WEB_APP_NIC_E1000E
using nic = host::e1000e_nic;
constexpr const char* image_name = "uefi-e1000e";
#else
using nic = host::igb_nic;
constexpr const char* image_name = "uefi-igb";
#endif
template <class Emit>
void report_nic(Emit& emit, const nic::device& device) {
  const auto& n = device.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"rx_errors", n.rx_errors},
                                  {"rx_fragmented", n.rx_fragmented},
                                  {"rx_bad_length", n.rx_bad_length},
                                  {"rx_copied", n.rx_copied},
                                  {"dma_map_failures", n.dma_map_failures},
                                  {"interrupt_rearms", n.interrupt_rearms},
                                  {"link_changes", n.link_changes}};
  emit(nic::name, std::span<const telemetry::counter>(v));
}
#else
using nic = host::virtio_nic;
constexpr const char* image_name = "uefi-virtio";
template <class Emit>
void report_nic(Emit& emit, const nic::device& device) {
  const auto& n = device.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"rx_short", n.rx_short},
                                  {"bad_used", n.bad_used},
                                  {"notifications", n.notifications},
                                  {"tx_csum_offloaded", n.tx_csum_offloaded},
                                  {"tx_segmented", n.tx_segmented},
                                  {"rx_csum_valid", n.rx_csum_valid},
                                  {"link_changes", n.link_changes},
                                  {"needs_reset", n.needs_reset}};
  emit("virtio", std::span<const telemetry::counter>(v));
}
#endif

// The test images serve /stats: the bulk test image, and the TLS test image (its tests read
// the https and frame counters there).
#if defined(VTR_WEB_APP_TEST_SERVICES) || defined(VTR_WEB_APP_TLS_TEST)
constexpr bool stats_route = true;
#else
constexpr bool stats_route = false;
#endif

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }

// The app's part on the host's service set: the routes behind front, their state, and the
// counters /stats and the dump read from the machine and the set's parts. Built once by the
// set, after its parts, and lives as the image.
class uefi_app {
public:
  using frames_type = web_app::frame_pools; // the set's frames: every connection's, the parts'
  using router_type = web_app::owner_router<exec::executor, uefi_app, stats_route>;

  // `running` and `set` live as the image.
  template <class Services>
  uefi_app(host::nic_machine<nic>& running, Services& set)
      : board_(&running), frames_(&set.frames()), http_(&set.server_stats()),
        responder_(&set.template part<web::mdns>()),
        hello_{&running.ex, running.ex.now(), image_name, &label_},
        handler_{make_router(), &hello_.served} {
    label_ = responder_->hostname();
    if constexpr (Services::template has<web::test_services>) {
      discard_ = &set.template part<web::test_services>().discard_stats();
      chargen_ = &set.template part<web::test_services>().chargen_stats();
    }
#ifdef VTR_WEB_APP_TLS
    tls_ = &set.template part<web::https<web::tls_credentials>>().server();
#endif
  }

  [[nodiscard]] web_app::front<router_type>& handler() noexcept { return handler_; }

  // The app's settings: http's defaults, with lingering rejections (app.hpp).
  [[nodiscard]] http::server_config server_config() const noexcept {
    http::server_config cfg{};
    cfg.lingering_rejections = web_app::lingering_rejections;
    return cfg;
  }

  // Every library's counters every 30 s (the soak test compares the resource gauges among
  // them between quiet points: examples/web-app/tests/soak_test.py). The only timer of the
  // composition itself: an idle image otherwise wakes only for protocol timers.
  vtr::task<void> run(io::cancel_token stop) {
    return web_app::report::every(board_->ex, time::seconds(30), dump{this}, stop);
  }

  // The counters at /stats and in the dump, in app.hpp's order: HTTP, mDNS, the frames, the
  // bulk services, HTTPS; then the machine's.
  template <class Emit>
  void counters(Emit&& emit) {
    web_app::report::http(emit, *http_);
    web_app::report::mdns(emit, responder_->stats());
    web_app::report_frames(emit, *frames_);
    if (discard_ != nullptr)
      web_app::report_bulk(emit, *discard_, *chargen_);
#ifdef VTR_WEB_APP_TLS
    tls_->report(emit);
#endif
    web_app::report::stack(emit, board_->stack);
    web_app::report::dhcp(emit, board_->dhcp.stats());
    report_nic(emit, board_->nic);
    web_app::report::executor(emit, board_->ex);
    web_app::report::pool(emit, "pool.conn", host::conn_pool());
    web_app::report::pool(emit, "pool.resp", host::resp_pool());
    web_app::report::pool(emit, "pool.mdns", responder_->pool());
    web_app::report::pool(emit, "pool.dhcp", board_->dhcp_pool);
    web_app::report::pool(emit, "pool.tx", board_->tx_pool);
    web_app::report::pool(emit, "pool.rx", board_->rx_pool);
    web_app::report::pool(emit, "pool.reasm", board_->reasm_pool);
    const auto fr = platform::default_frames();
    const telemetry::counter f[] = {{"allocated", fr.allocations},
                                    {"fallbacks", fr.fallbacks},
                                    telemetry::gauge("in_use", fr.in_use),
                                    {"largest", fr.largest}};
    emit("platform_frames", std::span<const telemetry::counter>(f));
  }

private:
  using greeting_type = web_app::greeting<exec::executor>;
  using mdns_part = web_host::native_mdns<frames_type, host::ready_line>;

  // The dump's body: the counters, then the uptime.
  struct dump {
    uefi_app* owner;
    void operator()() const {
      platform::print("vtr.dump\n");
      owner->counters(web_app::report::to_sink{to_serial, nullptr});
      platform::print("vtr.uptime_ms %lld\n", ms(owner->board_->ex.now()));
    }
  };

  // The router over the greeting (and the stats page): both are members, so it lives as
  // this.
  router_type make_router() noexcept {
#if defined(VTR_WEB_APP_TEST_SERVICES) || defined(VTR_WEB_APP_TLS_TEST)
    return router_type(hello_, stats_);
#else
    return router_type(hello_);
#endif
  }

  host::nic_machine<nic>* board_;
  frames_type* frames_;
  const http::server_stats* http_;
  const mdns_part* responder_;
  const web_host::bulk_stats* discard_ = nullptr; // the test services' (null: none)
  const web_host::bulk_stats* chargen_ = nullptr;
#ifdef VTR_WEB_APP_TLS
  const web_host::https_server<net::legacy::tcp_listener, frames_type>* tls_ = nullptr;
#endif
  const char* label_ = nullptr; // the responder's current label (it may be renamed)
  greeting_type hello_;         // "/" and the request count
  // "/stats" in a test image; nothing otherwise.
  [[no_unique_address]] std::conditional_t<stats_route, web_app::stats_page<uefi_app>,
                                           web_app::no_stats_page> stats_{this};
  web_app::front<router_type> handler_; // after hello_ and stats_, which it refers to
};

#ifdef VTR_WEB_APP_TLS
// The compiled credentials: the leaf and its intermediates, as the image lives. Given
// credentials, the image links nothing of the host's self-signed identity.
web::https<web::tls_credentials> secure() noexcept {
#ifdef VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS
  platform::print("tls: THROWAWAY credentials made for this build: no client trusts them "
                  "(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS; CI and development only)\n");
#endif
  static const auto chain = web_app::compiled_chain();
  return web::https{.credentials = web::tls_credentials(chain, web_app::compiled_key())};
}
#endif

} // namespace

// The options live as the image: run_services returns only when the machine cannot start.
int vtr::platform::app_main() noexcept {
#if defined(VTR_WEB_APP_TLS)
  using secure_option = web::https<web::tls_credentials>;
  using set = host::option_services<uefi_app, nic, web::mdns, secure_option>;
  return host::run_services<set, nic>(
      std::tuple<const web::mdns&, const secure_option&>(web::mdns("vtr"), secure()));
#elif defined(VTR_WEB_APP_TEST_SERVICES)
  using set = host::option_services<uefi_app, nic, web::mdns, web::test_services>;
  return host::run_services<set, nic>(std::tuple<const web::mdns&, const web::test_services&>(
      web::mdns("vtr"), web::test_services{}));
#else
  using set = host::option_services<uefi_app, nic, web::mdns>;
  return host::run_services<set, nic>(std::tuple<const web::mdns&>(web::mdns("vtr")));
#endif
}
