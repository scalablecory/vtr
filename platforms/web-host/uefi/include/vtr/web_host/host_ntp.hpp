// The UEFI host's part for web::ntp (decision 0108 items 8 to 12), which <vtr/web/ntp.hpp>
// includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on the machine's stack
// and executor, resolving the pool's name through a resolver of its own that follows the
// lease's DNS server (lease_resolver), both keyed from the root generator. The pool starts
// once a lease names a DNS server: until then it would only fail its lookups and back off.
// The clock starts at the firmware's RTC (platform::rtc_seconds, rtc_seed.hpp), still
// unset until NTP sets it; an RTC that fails or reads an implausible time leaves it
// unseeded, which the event log says.
// With web::event_log the service's events and each answer go to the log (the set points
// the part at it, report_to).
#pragma once

#include <expected>
#include <string_view>
#include <type_traits>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/rtc_seed.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The NTP part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<web::ntp, Context> {
public:
  using reports_type = reports_of<Context>;
  using lookup_type = lease_resolver<base_resolver, reports_type>;
  using service_type = web_host::ntp_service<net::legacy::udp_socket_source, exec::executor,
                                             lookup_type, reports_type>;
  // How often the part looks for the first lease's DNS server before it starts the pool.
  static constexpr time::duration lease_check = time::milliseconds(250);

  explicit option_part(const Context& context)
      : running_(&context.running), sockets_(net::udp_socket_source{&context.running.stack}),
        base_(sockets_, context.running.ex, resolver_pool_,
              dns::config{.seed = context.running.new_key()}),
        following_(base_, context.running.host),
        service_(sockets_, context.running.ex, following_, context.template option<web::ntp>(),
                 context.running.new_key()) {
    // The firmware's RTC as the clock's start (rtc_seed.hpp): the first step is then its
    // error, not years.
    const auto read = platform::rtc_seconds();
    const web_host::rtc_seed seeded = web_host::seed_clock(
        service_.clock(), read ? std::expected<std::int64_t, std::string_view>(*read)
                               : std::unexpected(uefi::describe(read.error())));
    if constexpr (web_host::reports_anything<reports_type>)
      seed_ = seeded;
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the service's events and the answers go (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    following_.report_to(reports);
    service_.report_to(reports);
    reports.ntp_seeded(seed_);
  }

  // The client's polls from the start (it has no server until the pool adds one), and the
  // pool's upkeep once a lease names a DNS server, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    running_->ex.spawn(service_.poll(stop));
    while (!stop.requested() && running_->host.dns_server() == io::ipv4_address{})
      co_await io::pause_until(running_->ex, running_->ex.now() + lease_check, stop);
    if (!stop.requested())
      co_await service_.keep(stop);
  }

  [[nodiscard]] web::wall_clock& clock() noexcept { return service_.clock(); }
  [[nodiscard]] const service_type& service() const noexcept { return service_; }

private:
  machine* running_;
  fixed_buffer_pool<2048, 4> resolver_pool_;
  net::legacy::udp_socket_source sockets_;
  base_resolver base_;
  lookup_type following_;
  service_type service_; // after the resolver it refers to
  // How the clock was seeded, for report_to (only with the event log).
  [[no_unique_address]] std::conditional_t<web_host::reports_anything<reports_type>,
                                           web_host::rtc_seed, web_host::no_rtc_seed> seed_{};
};

} // namespace vtr::web::uefi_host
