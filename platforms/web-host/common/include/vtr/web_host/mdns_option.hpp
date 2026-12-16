// The mDNS host option, `web::mdns` (options.hpp, decision 0104), which <vtr/web/mdns.hpp>
// declares for an application and each host's part for it includes. Its own header because
// its constructor checks the label with the mdns library's rule at compile time.
#pragma once

#include <vtr/mdns/names.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// An application's request for mDNS (RFC 6762): the host answers for `<name>.local` with
// its address, advertises the table with DNS-SD (RFC 6763) as `_http._tcp` on the HTTP port
// (and `_https._tcp` on the HTTPS port with web::https), probes and announces again after a
// carrier change (RFC 6762 13), and reports ready once the name is announced. With
// web::https the leaf certificate must cover `<name>.local`: the host refuses to start
// otherwise. Every host serves it; the Linux host on one interface (decision 0108 item 30).
struct mdns {
  // `label`: the host label without ".local", 1 to mdns::max_hostname bytes; a literal (it
  // must outlive the host). Anything else does not compile.
  explicit consteval mdns(const char* label) : name(label) {
    if (!vtr::mdns::valid_hostname(label))
      throw "web::mdns: the label is 1 to mdns::max_hostname bytes";
  }
  const char* name; // the label as given; the responder's current one may be renamed
  static constexpr web_host::option_needs needs{.udp_sockets = 1};
};

} // namespace vtr::web
