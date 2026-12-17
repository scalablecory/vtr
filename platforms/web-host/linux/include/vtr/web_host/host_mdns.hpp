// The Linux host's part for web::mdns (decision 0108 item 30), which <vtr/web/mdns.hpp>
// includes: the mDNS responder on a kernel UDP socket over the ring (dual-stack with
// web::ipv6: AAAA beside A, joined to ff02::fb too), answering for the option's label on one
// interface: `--interface IF`, else the one the first default IPv4 route leaves by. The OS
// owns the addresses, so the part reads them (detail/interface.hpp) at start and again on
// each rtnetlink message about links, addresses or IPv4 routes, never on a timer: when the
// interface changes it moves the group memberships to it, on each change it tells the
// responder (address_changed), and when the interface starts running again, link_changed.
// Port 5353 is shared with another responder on the host (avahi) by SO_REUSEADDR (RFC 6762
// 15.1); every datagram leaves with TTL and hop limit 255. Keyed from getrandom(2); it
// advertises the HTTP port as `_http._tcp` (and the HTTPS port as `_https._tcp` with
// web::https) and prints the ready lines on stdout when the name is first served, and again
// when a conflict renames it; with
// web::event_log each state and address change is logged too (mdns_reports.hpp).
#pragma once

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unistd.h>
#include <vtr/mdns/responder.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/detail/interface.hpp>
#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/mdns_reports.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web::linux_host {

// Prints the ready lines (hello_mdns_linux_test.py reads them: change both) when the
// responder first serves its name, and again when it serves another (a conflict's rename,
// RFC 6762 9): the HTTP URL by the name, and the HTTPS one when `https` is a port.
struct mdns_ready_line {
  std::uint16_t http = 0;
  std::uint16_t https = 0; // 0: no HTTPS
  // The name the last ready lines gave (empty before the first), the size of the
  // responder's label; set at each serving state that names another.
  char printed[64] = {};
  void state_changed(vtr::mdns::state now, const char* hostname) noexcept {
    const std::string_view name(hostname);
    if (now != vtr::mdns::state::serving || name == std::string_view(printed))
      return;
    printed[name.copy(printed, sizeof printed - 1)] = 0;
    std::printf("serving on http://%s.local:%u/\n", hostname, unsigned{http});
    if (https != 0)
      std::printf("serving on https://%s.local:%u/\n", hostname, unsigned{https});
    std::fflush(stdout);
  }
};

// The responder over the ring with its interface watch, reporting to `Reports`,
// dual-stack with web::ipv6 (`V6`); `Named` (a self-signed web::https): the name answered
// for goes to a name_watch at each state change (watch_names). Built by run_with, opened
// before the application serves, and never moved (the responder refers to the socket, the
// services, the cached state and the watch).
template <class Reports, bool V6, bool Named>
class mdns_part {
public:
  static constexpr std::size_t max_services = 2; // _http._tcp, _https._tcp
  using socket_type = std::conditional_t<V6, uring::legacy::udp6_socket, uring::legacy::udp_socket>;
  using reported_type =
      std::conditional_t<web_host::reports_anything<Reports>,
                         web_host::detail::reported_states<mdns_ready_line, Reports>,
                         mdns_ready_line>;
  using observer_type =
      std::conditional_t<Named, web_host::detail::watched_names<reported_type>, reported_type>;
  using responder_type = vtr::mdns::responder<socket_type, exec::executor, observer_type,
                                              alloc::default_pool, max_services>;

  // The mdns option among `options` must outlive this.
  template <class... Options>
  explicit mdns_part(std::tuple<const Options&...> options) noexcept
      : option_(&std::get<const mdns&>(options)) {}
  mdns_part(const mdns_part&) = delete;
  mdns_part& operator=(const mdns_part&) = delete;
  ~mdns_part() {
    if (events_ >= 0)
      ::close(events_);
  }

  // Binds port 5353 beside any other responder, opens the rtnetlink socket, reads the
  // interface (a notice on stderr when there is none yet) and builds the responder
  // advertising `http_port` and `https_port` (0: none); `ring` and `ex` must outlive this.
  // False, with the reason on stderr, when the socket or the rtnetlink socket cannot be
  // opened.
  bool open(uring::ring& ring, exec::executor& ex, std::uint16_t http_port,
            std::uint16_t https_port) {
    const web_host::served_ports ports{.http = http_port, .https = https_port};
    ring_ = &ring;
    auto bound = bind(ring);
    if (!bound || !detail::send_with_ttl_255(bound->fd(), V6)) {
      std::fprintf(stderr, "mdns: cannot bind UDP port 5353\n");
      return false;
    }
    socket_.emplace(std::move(*bound));
    events_ = detail::open_route_events();
    if (events_ < 0) {
      std::fprintf(stderr, "mdns: no interface events (rtnetlink: %s)\n", std::strerror(errno));
      return false;
    }
    refresh(false);
    std::size_t count = 0;
    services_[count++] = {option_->name, "_http._tcp", ports.http, path_txt};
    if (ports.https != 0)
      services_[count++] = {option_->name, "_https._tcp", ports.https, path_txt};
    const observer_type observer = observer_of(mdns_ready_line{ports.http, ports.https});
    if constexpr (V6)
      responder_.emplace(*socket_, ex, pool_, &address_of,
                         vtr::mdns::ipv6_options{.addresses = &addresses6_of, .on_link = &on_link6},
                         this, config(), observer);
    else
      responder_.emplace(*socket_, ex, pool_, &address_of, this, config(), observer);
    if (!responder_->set_services(std::span<const vtr::mdns::service>(services_.data(), count)))
      vtr::panic("web host: the table's DNS-SD records do not fit a pool buffer");
    return true;
  }

  // Where the state changes are reported from now on (run_with, with web::event_log).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }
  // With `Named`: `named(target, label)` hears the label answered for at each state change
  // from now on (run_with, before start).
  void watch_names(web_host::name_watch::function named, void* target) noexcept
    requires Named
  {
    watch_ = {.named = named, .target = target};
  }

  // Spawns the responder and the interface watch on `ex` until `stop`.
  void start(exec::executor& ex, io::cancel_token stop) {
    ex.spawn(responder_->run(stop));
    ex.spawn(watch(ex, stop));
  }

  [[nodiscard]] const vtr::mdns::responder_stats& stats() const noexcept {
    return responder_->stats();
  }

private:
  static io::result<socket_type> bind(uring::ring& ring) {
    if constexpr (V6)
      return uring::legacy::bind(ring, io::ipv6_endpoint{io::ipv6_address::any(), vtr::mdns::port},
                                 uring::udp6_options{.reuse_address = true});
    else
      return uring::legacy::bind(ring, io::ipv4_endpoint{io::ipv4_address::any(), vtr::mdns::port},
                                 uring::udp_options{.reuse_address = true});
  }

  // Reads the interface again after each rtnetlink message: any message may change what
  // read_interface sees. A link message saying the interface is not running counts as the
  // link going down even when it runs again by the time it is read, so a carrier lost and
  // found between two reads still makes the responder probe again. A failed read (ENOBUFS:
  // messages were dropped) reads the interface too, then waits a second before the next.
  vtr::task<void> watch(exec::executor& ex, io::cancel_token stop) {
    while (!stop.requested()) {
      auto read = co_await io::slot_awaiter<uring::read_ops>{*ring_, events_pool_.try_acquire(),
                                                             events_, stop};
      if (!read.status && read.status.error() == io::error::canceled)
        co_return;
      if (read.status && detail::link_went_down(read.buffer.bytes(), now_.index))
        now_.running = false;
      refresh(true);
      if (!read.status)
        co_await io::pause_until(ex, ex.now() + time::seconds(1), stop);
    }
  }

  // Reads the interface named by --interface, or the default route's, and applies what
  // changed; `tell` (after the start): the responder hears of it. At the start, and when the
  // interface changes, a missing one is a notice on stderr (examples/hello-web's
  // hello_linux_test.py and services_linux_test.py read them: change both).
  void refresh(bool tell) noexcept {
    char name[IF_NAMESIZE]{};
    bool named = true;
    if (settings.interface != nullptr)
      std::strncpy(name, settings.interface, IF_NAMESIZE - 1);
    else
      named = detail::default_route_interface(name);
    const detail::interface_state next =
        named ? detail::read_interface(name, V6) : detail::interface_state{};
    if (next.index != now_.index || !tell) {
      if (!detail::move_groups(socket_->fd(), now_.index, next.index, V6))
        std::fprintf(stderr, "mdns: cannot join the mDNS group on %s: %s\n", name,
                     std::strerror(errno));
      if (next.index == 0 && settings.interface == nullptr)
        std::fprintf(stderr,
                     "mdns: no default route (--interface IF names one): %s.local waits for an "
                     "interface\n",
                     option_->name);
      else if (next.index == 0)
        std::fprintf(stderr, "mdns: no interface %s: %s.local waits for it\n", name, option_->name);
    }
    const bool relinked = next.running && !now_.running;
    const bool changed = !(next == now_);
    now_ = next;
    if (!tell)
      return;
    if (relinked)
      responder_->link_changed(true);
    else if (changed)
      responder_->address_changed();
  }

  // The responder's view of the cached interface. Its addresses stay while it is not
  // running (the OS keeps them), so the probe on its return comes from link_changed.
  static io::ipv4_address address_of(void* self) noexcept {
    return static_cast<const mdns_part*>(self)->now_.address;
  }
  static bool on_link(void* self, io::ipv4_address source) noexcept {
    const detail::interface_state& now = static_cast<const mdns_part*>(self)->now_;
    return !now.address.is_any() &&
           (source.value & now.mask.value) == (now.address.value & now.mask.value);
  }
  static std::size_t addresses6_of(void* self, std::span<io::ipv6_address> out) noexcept {
    const detail::interface_state& now = static_cast<const mdns_part*>(self)->now_;
    std::size_t count = 0;
    for (; count < now.count6 && count < out.size(); ++count)
      out[count] = now.addresses6[count];
    return count;
  }
  static bool on_link6(void* self, const io::ipv6_address& source) noexcept {
    const detail::interface_state& now = static_cast<const mdns_part*>(self)->now_;
    for (std::size_t i = 0; i < now.count6; ++i)
      if (source.matches(now.addresses6[i], now.prefixes6[i]))
        return true;
    return false;
  }

  observer_type observer_of(mdns_ready_line ready) const noexcept {
    if constexpr (Named)
      return {reported_of(ready), &watch_};
    else
      return reported_of(ready);
  }
  reported_type reported_of(mdns_ready_line ready) const noexcept {
    if constexpr (web_host::reports_anything<Reports>)
      return {ready, &reports_, option_->name};
    else
      return ready;
  }
  vtr::mdns::config config() const {
    vtr::mdns::config c{.seed = new_key()};
    c.hostname = option_->name;
    c.on_link = &on_link;
    c.address_poll = time::duration::zero(); // refresh calls address_changed
    return c;
  }

  // The TXT record of each instance: "path=/" (RFC 6763 6.3). Mirrored in
  // common/include/vtr/web_host/native_mdns.hpp: change both.
  static constexpr std::byte path_txt[] = {std::byte{6},   std::byte{'p'}, std::byte{'a'},
                                           std::byte{'t'}, std::byte{'h'}, std::byte{'='},
                                           std::byte{'/'}};

  const mdns* option_;
  uring::ring* ring_ = nullptr; // open's
  // Both pools take their slabs from the system pages on first use (decision 0113 item 7).
  paged_buffer_pool<> pool_{2048}; // queries in, answers out
  // The rtnetlink read's: a page holds a link message whole (one per datagram; a longer
  // datagram is cut, and only its first messages are seen).
  paged_buffer_pool<> events_pool_{4096};
  std::optional<socket_type> socket_; // port 5353, from open
  int events_ = -1;                   // the rtnetlink socket, from open
  detail::interface_state now_{};     // refresh's last read
  std::array<vtr::mdns::service, max_services> services_{};
  [[no_unique_address]] Reports reports_{}; // set by report_to; the observer points here
  struct no_watch {};
  // With `Named`, set by watch_names; the observer points here.
  [[no_unique_address]] std::conditional_t<Named, web_host::name_watch, no_watch> watch_{};
  std::optional<responder_type> responder_; // from open, after what it refers to
};

// The part for web::mdns, dual-stack with web::ipv6 (`V6`), its names watched with a
// self-signed web::https (`Named`).
template <class Reports, bool V6, bool Named>
struct mdns_part_for<true, Reports, V6, Named> {
  using type = mdns_part<Reports, V6, Named>;
};

} // namespace vtr::web::linux_host
