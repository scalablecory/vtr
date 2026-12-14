// Composition root: the bootable UEFI images, on the UEFI web host's machine
// (platforms/web-host/uefi, <vtr/web_host/uefi.hpp>): the host seeds the root generator,
// brings up the NIC with its MSI-X, the native stack and the DHCP client, prints the boot
// lines and runs the loop; this file is the service set it runs (`services`): the app's
// mDNS and HTTP (and, by macro, the test services and HTTPS), the counter dump, and the
// ready line.
//
// The NIC is the host's template parameter, chosen here at compile time (decision 0060):
// virtio-net by default, x86-64 (x86_64-uefi) or AArch64 (aarch64-uefi); QEMU q35's Intel
// 82574L with VTR_WEB_APP_NIC_E1000E or 82576 with VTR_WEB_APP_NIC_IGB (x86-64 only). An
// image holds its own NIC's driver alone (the footprint gates check it).
//
// The TLS images (VTR_WEB_APP_TLS) also serve HTTPS on port 443 (https.hpp). Their
// credentials are compiled in from the header VTR_WEB_APP_TLS_CREDENTIALS names (no
// default: without it the image does not compile); the DRBG is instantiated from
// RDSEED/RDRAND (RNDR on AArch64). The test image (web_app_uefi_tls_test,
// VTR_WEB_APP_TLS_TEST) has the test credentials and /stats; a shipped one
// (web_app_uefi_tls) refuses the test credentials at compile time (credentials_check.hpp)
// and serves no /stats; it takes throwaway credentials only when the build asked for them
// (VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, credentials.cmake), and says so at boot.
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"
#ifdef VTR_WEB_APP_TLS
#ifndef VTR_WEB_APP_TLS_CREDENTIALS
#error "a TLS image names its credentials header with VTR_WEB_APP_TLS_CREDENTIALS (no default)"
#endif
#include "https.hpp"
#include VTR_WEB_APP_TLS_CREDENTIALS

#include "credentials_check.hpp"
#endif

#include <vtr/core/panic.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/web_host/uefi.hpp>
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

fixed_buffer_pool<2048, 16> mdns_pool;
#ifdef VTR_WEB_APP_TEST_SERVICES
// The bulk services' frames for segmentation offload (HOST_TSO4/6): up to 64 KiB of
// segments each, cut by the device. Only the test image on a NIC that segments (virtio-net),
// which serves bulk data, pays.
void use_segmentation(net::stack& st) noexcept {
  if constexpr (io::segmenting_packet_device<nic::device>) {
    static fixed_buffer_pool<65536, 8> tso_pool;
    st.use_segmentation(tso_pool); // used when the device negotiated segmentation
  } else {
    (void)st;
  }
}
#endif

#ifdef VTR_WEB_APP_TLS
// The image has no wall clock. The TLS server issues no tickets, so it reads this for
// nothing a client sees; milliseconds since power-on stand in.
struct uptime_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};
using https_type = web_app::https_server<net::legacy::tcp_listener>;

// The HTTPS server over the compiled credentials, its DRBG from the platform's entropy;
// panics when there is no DRBG or the key is bad (the image cannot serve HTTPS).
https_type& make_https(exec::executor& ex) noexcept {
  // The DRBG refers to the entropy source for its reseeds: both live as long as the image.
  static platform::entropy tls_entropy;
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(tls_entropy)});
  std::array<std::byte, 32> d{};
  for (std::size_t i = 0; i < d.size(); ++i)
    d[i] = static_cast<std::byte>(web_app::credentials::key[i]);
  auto key = web_app::tls_signer::from_private(d);
  crypto::wipe(d); // the key's copy on this stack
  if (!drbg || !key)
    vtr::panic("tls: no DRBG (entropy) or a bad key");
#ifdef VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS
  platform::print("tls: THROWAWAY credentials made for this build: no client trusts them "
                  "(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS; CI and development only)\n");
#endif
  static crypto::hmac_drbg tls_drbg = std::move(*drbg);
  static const web_app::tls_signer tls_key = std::move(*key);
  // The leaf and its intermediates; https_server checks the key against the leaf.
  static const auto chain = web_app::compiled_chain();
  static uptime_clock tls_clock{&ex};
  static https_type https_srv({.random = tls_drbg,
                               .clock = tls::clock_ref(tls_clock),
                               .credentials = web_app::tls_credentials(chain, tls_key)});
  return https_srv;
}
#endif

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

// The app's environment on the host's machine: the machine's executor, stack, DHCP client
// and NIC, the sockets the services bound, and the counters the soak test reads.
struct env {
  host::nic_machine<nic>& board; // the host's machine
  net::legacy::tcp_listener& listener;
  net::legacy::udp_socket& mdns;
#ifdef VTR_WEB_APP_TEST_SERVICES
  // The test image (web_app_uefi_test) also serves TCP discard, chargen and /stats.
  net::legacy::tcp_listener& discard;
  net::legacy::tcp_listener& chargen;
  static constexpr bool stats_route = true;
  net::legacy::tcp_listener& discard_listener() { return discard; }
  net::legacy::tcp_listener& chargen_listener() { return chargen; }
#endif
#ifdef VTR_WEB_APP_TLS
#ifdef VTR_WEB_APP_TLS_TEST
  // The TLS test image serves /stats (its tests read the https and frame counters there);
  // no TLS image serves the bulk services.
  static constexpr bool stats_route = true;
#endif
  https_type& tls;
  net::legacy::tcp_listener& secure;
  https_type& https() { return tls; }
  net::legacy::tcp_listener& https_listener() { return secure; }
#endif

  // Address changes come from the host (services::address_changed), so neither the
  // responder nor the console polls for them; readiness comes from the responder.
  static constexpr bool address_events = true;
  void on_mdns_state(mdns::state s, const char* hostname) noexcept;

  exec::executor& timers() { return board.ex; }
  exec::executor& spawner() { return board.ex; }
  net::legacy::tcp_listener& http_listener() { return listener; }
  net::legacy::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return board.stack.interface().address; }
  bool on_link(io::ipv4_address a) const noexcept { return board.stack.interface().on_link(a); }
  buffer_pool& conn_pool() { return host::conn_pool(); }
  buffer_pool& resp_pool() { return host::resp_pool(); }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return image_name; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng() { return board.rng; }

  template <class Emit>
  void report_counters(Emit&& emit) const {
    web_app::report::stack(emit, board.stack);
    web_app::report::dhcp(emit, board.dhcp.stats());
    report_nic(emit, board.nic);
    web_app::report::executor(emit, board.ex);
    web_app::report::pool(emit, "pool.conn", host::conn_pool());
    web_app::report::pool(emit, "pool.resp", host::resp_pool());
    web_app::report::pool(emit, "pool.mdns", ::mdns_pool);
    web_app::report::pool(emit, "pool.dhcp", board.dhcp_pool);
    web_app::report::pool(emit, "pool.tx", board.tx_pool);
    web_app::report::pool(emit, "pool.rx", board.rx_pool);
    web_app::report::pool(emit, "pool.reasm", board.reasm_pool);
    const auto fr = platform::default_frames();
    const telemetry::counter f[] = {{"allocated", fr.allocations},
                                    {"fallbacks", fr.fallbacks},
                                    telemetry::gauge("in_use", fr.in_use),
                                    {"largest", fr.largest}};
    emit("platform_frames", std::span<const telemetry::counter>(f));
  }
};

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }

// Readiness on the serial console from the responder's observer (the host prints the
// address).
bool reported_ready = false;
void env::on_mdns_state(mdns::state s, const char* hostname) noexcept {
  if (s != mdns::state::serving || std::exchange(reported_ready, true))
    return;
#ifdef VTR_WEB_APP_TLS
  platform::print("ready: %s.local serving HTTP and HTTPS at %lld ms since power-on\n", hostname,
                  ms(board.ex.now()));
#else
  platform::print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
                  ms(board.ex.now()));
#endif
}

// Every library's counters every 30 s (the soak test compares the resource gauges among
// them between quiet points: examples/web-app/tests/soak_test.py). The only timer of the
// composition itself: an idle image otherwise wakes only for protocol timers
// (report.hpp's every()).
struct dump {
  exec::executor* ex;
  web_app::app<env>* a;
  void operator()() const {
    platform::print("vtr.dump\n");
    a->counters(web_app::report::to_sink{to_serial, nullptr});
    platform::print("vtr.uptime_ms %lld\n", ms(ex->now()));
  }
};
task<void> dump_counters(exec::executor& ex, web_app::app<env>& a, io::cancel_token stop) {
  co_await web_app::report::every(ex, time::seconds(30), dump{&ex, &a}, stop);
}

// The service set the host runs (<vtr/web_host/uefi.hpp>): the sockets the app serves,
// bound on the host's stack, the env over them and the app. Built once, as the image.
struct services {
  // The stack every native composition builds (native.hpp: 48 connections in the TLS
  // builds, 32 otherwise).
  static constexpr net::stack_limits stack_limits = native_limits;
  static constexpr bool reports_ready = true; // env::on_mdns_state, once mDNS announces

  // `running` lives as the image.
  explicit services(host::nic_machine<nic>& running)
      : listener(host::listen_or_panic(running.stack, 80)),
        mdns_socket(host::bind_or_panic(running.stack, mdns::port)),
#ifdef VTR_WEB_APP_TEST_SERVICES
        discard(host::listen_or_panic(running.stack, 9)),  // TCP discard (RFC 863)
        chargen(host::listen_or_panic(running.stack, 19)), // TCP chargen (RFC 864)
#endif
#ifdef VTR_WEB_APP_TLS
        secure(host::listen_or_panic(running.stack, 443)),
#endif
        environment{make_env(running)}, application(environment) {
#ifdef VTR_WEB_APP_TEST_SERVICES
    use_segmentation(running.stack);
#endif
    running.stack.join_group(mdns::group);
  }

  env make_env(host::nic_machine<nic>& running) noexcept {
#if defined(VTR_WEB_APP_TLS)
    return env{running, listener, mdns_socket, make_https(running.ex), secure};
#elif defined(VTR_WEB_APP_TEST_SERVICES)
    return env{running, listener, mdns_socket, discard, chargen};
#else
    return env{running, listener, mdns_socket};
#endif
  }

  task<void> run(io::cancel_token stop) {
    exec::executor& ex = environment.board.ex;
    ex.spawn(dump_counters(ex, application, stop));
    co_await application.run(stop);
  }
  void address_changed() noexcept { application.address_changed(); }
  // Carrier loss and return reach mDNS (which probes and announces again) after DHCP.
  void link_changed(bool up) noexcept { application.responder.link_changed(up); }

  net::legacy::tcp_listener listener; // port 80
  net::legacy::udp_socket mdns_socket;
#ifdef VTR_WEB_APP_TEST_SERVICES
  net::legacy::tcp_listener discard;
  net::legacy::tcp_listener chargen;
#endif
#ifdef VTR_WEB_APP_TLS
  net::legacy::tcp_listener secure; // port 443
#endif
  env environment;
  web_app::app<env> application;
};

} // namespace

int vtr::platform::app_main() noexcept { return host::run_services<services, nic>(); }
