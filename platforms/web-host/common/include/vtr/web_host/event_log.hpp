// The event log a web host keeps for an application that asks for it (decision 0108 items
// 24 and 25): the option `web::event_log` (or `web::event_log_at<level>` for another
// minimum level), and `host_events`, the logger every host builds over its own sinks with
// one function per event its seams report:
//
//   dhcp  address(addr, dns), address_lost()     the UEFI host's lease bound or given up
//   net   link(up)                               the UEFI host's carrier changes
//   dns   answered(name, type, answer)           each lookup, through the DNS hook
//   http  request(head, status, took),           each request, through logged_handler
//         request_failed(head, took)             (request_log.hpp); a throw is an error
//   tls   handshake(name, alpn),                 each HTTPS handshake, through the TLS hook
//         handshake_failed(has_alert, alert, from_peer)
//
// The NTP service (`web::ntp`, decision 0108 items 8 and 9) reports its adjustments and
// association events here too once a host runs it; no host does yet, so there is no
// function for them: `logger()` is where they go.
//
// The levels: a request answered 2xx or 3xx is info, 4xx notice, 5xx warning, a throw an
// error; a lookup that found an address info, any other answer a warning; a handshake info,
// a failed one a warning; a lease info, losing it or the carrier a warning.
//
// Which sinks, and where the drain runs, are the host's (its <vtr/web_host/host_log.hpp>):
// the serial console and the display on the images, stderr on Linux, a recording in the
// twin. Every call is noexcept and never fails its caller (log's rule); a host part calls
// them on its core only.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/dns/resolver.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/text.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web {

// The option (a host_option, decision 0104): the host logs its events at `Min` and above.
template <log::level Min>
struct event_log_at {
  static constexpr web_host::option_needs needs{};
  static constexpr bool logs_events = true; // how a host finds it among the options
  static constexpr log::level min_level = Min;
};
// The event log at info and above: `web::run<Api>(state, web::event_log{})`.
using event_log = event_log_at<log::level::info>;

} // namespace vtr::web

namespace vtr::web_host {

// The logger's configuration for an event_log_at<Min>: log's defaults with its level.
template <log::level Min>
struct event_config : log::config {
  static constexpr log::level min_level = Min;
};

// The status line's text the hosts with a display show (`format_status`): the address
// (or "no address"), the uptime as H:MM:SS, the requests served, the NTP state. Mirrored
// in examples/hello-web/tests/hello_qemu_test.py (STATUS_LINE): change both.
inline std::string_view format_status(std::span<char> out, io::ipv4_address address,
                                      time::duration up, std::uint64_t requests) noexcept {
  log::buffer_out text(out);
  text.write("vtr  ");
  if (address == io::ipv4_address{}) {
    text.write("no address");
  } else {
    char digits[16];
    text.write(std::string_view(digits, io::format(address, digits)));
  }
  const std::uint64_t seconds = up.ns > 0 ? static_cast<std::uint64_t>(up.ns) / 1'000'000'000 : 0;
  text.write("  up ");
  log::write_unsigned(text, seconds / 3600);
  text.write(":");
  log::write_unsigned(text, seconds / 600 % 6);
  log::write_unsigned(text, seconds / 60 % 10);
  text.write(":");
  log::write_unsigned(text, seconds / 10 % 6);
  log::write_unsigned(text, seconds % 10);
  text.write("  requests ");
  log::write_unsigned(text, requests);
  text.write("  ntp not synchronized");
  return text.text();
}

// The logger of `Option` (an event_log_at) over `Sinks` (a log::sinks<...>) and the host's
// events (the header comment). While hooked it is the program's DNS and TLS hook
// (reports.hpp). Neither copied nor moved: the hooks point at it.
template <class Option, class Sinks>
class host_events {
public:
  using logger_type = log::logger<event_config<Option::min_level>, Sinks>;

  // `clock` stamps the records and times the requests; it must outlive this.
  host_events(time::clock_ref clock, Sinks sinks) noexcept : lg_(clock, std::move(sinks)) {}
  host_events(const host_events&) = delete;
  host_events& operator=(const host_events&) = delete;
  ~host_events() { unhook(); }

  // Makes this the program's DNS and TLS hook.
  void hook() noexcept {
    dns_hook = {this, &answered_hook};
    tls_hook = {this, &handshake_hook, &failed_hook};
  }
  // Clears the hooks that are this one's.
  void unhook() noexcept {
    if (dns_hook.context == this)
      dns_hook = {};
    if (tls_hook.context == this)
      tls_hook = {};
  }

  [[nodiscard]] logger_type& logger() noexcept { return lg_; }
  [[nodiscard]] time::instant now() const noexcept { return lg_.clock().now(); }
  // Requests reported since construction (failed ones included).
  [[nodiscard]] std::uint64_t requests() const noexcept { return requests_; }

  void address(io::ipv4_address addr, io::ipv4_address dns_server) noexcept {
    lg_.template info<log::cat::dhcp, "address {addr}, DNS server {dns}">(addr, dns_server);
  }
  void address_lost() noexcept { lg_.template warning<log::cat::dhcp, "address given up">(); }
  void link(bool up) noexcept {
    if (up)
      lg_.template info<log::cat::net, "link up">();
    else
      lg_.template warning<log::cat::net, "link down">();
  }

  void answered(const char* name, std::uint16_t type, const dns::result& answer) noexcept {
    const std::string_view asked = name != nullptr ? std::string_view(name) : std::string_view();
    if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_a)
      lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v4(0));
    else if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_aaaa)
      lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v6(0));
    else
      lg_.template warning<log::cat::dns, "{name}: {answer}">(asked, describe(answer.code));
  }

  void request(const http::request_head& head, std::uint16_t status, time::duration took) noexcept {
    ++requests_;
    if (status >= 500)
      lg_.template warning<log::cat::http, request_text>(head.method, head.target,
                                                         head.version_minor, status, took);
    else if (status >= 400)
      lg_.template notice<log::cat::http, request_text>(head.method, head.target,
                                                        head.version_minor, status, took);
    else
      lg_.template info<log::cat::http, request_text>(head.method, head.target, head.version_minor,
                                                      status, took);
  }
  void request_failed(const http::request_head& head, time::duration took) noexcept {
    ++requests_;
    lg_.template error<log::cat::http, "{method} {target} HTTP/1.{minor} threw: 500 {took}">(
        head.method, head.target, head.version_minor, took);
  }

  void handshake(std::string_view server_name, std::string_view alpn) noexcept {
    lg_.template info<log::cat::tls, "handshake for {name}, ALPN {alpn}">(
        server_name.empty() ? std::string_view("(no name)") : server_name,
        alpn.empty() ? std::string_view("(none)") : alpn);
  }
  void handshake_failed(bool has_alert, std::uint8_t alert, bool from_peer) noexcept {
    if (!has_alert)
      lg_.template warning<log::cat::tls, "handshake failed without an alert">();
    else if (from_peer)
      lg_.template warning<log::cat::tls, "handshake failed: the client's alert {alert}">(alert);
    else
      lg_.template warning<log::cat::tls, "handshake failed: alert {alert} sent">(alert);
  }

  // A lookup's status as the log shows it.
  [[nodiscard]] static constexpr std::string_view describe(dns::status code) noexcept {
    switch (code) {
    case dns::status::ok:
      return "no address";
    case dns::status::no_such_name:
      return "no such name";
    case dns::status::no_data:
      return "no records of the type";
    case dns::status::server_failure:
      return "server failure";
    case dns::status::timed_out:
      return "timed out";
    case dns::status::no_servers:
      return "no server";
    case dns::status::bad_name:
      return "not a host name";
    case dns::status::no_resources:
      return "no resources";
    case dns::status::canceled:
      return "canceled";
    }
    return "unknown";
  }

private:
  static constexpr log::message_text request_text{
      "{method} {target} HTTP/1.{minor} {status} {took}"};

  static void answered_hook(void* self, const char* name, std::uint16_t type,
                            const dns::result& answer) noexcept {
    static_cast<host_events*>(self)->answered(name, type, answer);
  }
  static void handshake_hook(void* self, std::string_view name, std::string_view alpn) noexcept {
    static_cast<host_events*>(self)->handshake(name, alpn);
  }
  static void failed_hook(void* self, bool has_alert, std::uint8_t alert, bool from_peer) noexcept {
    static_cast<host_events*>(self)->handshake_failed(has_alert, alert, from_peer);
  }

  logger_type lg_;
  std::uint64_t requests_ = 0; // request and request_failed add one each
};

} // namespace vtr::web_host
