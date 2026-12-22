// What an application includes to serve HTTP/3 beside HTTP/1.1 (and HTTP/2) on HTTPS
// (decision 0125 item 8): `web::h3` (<vtr/web_host/https_h3.hpp>), a host option that
// `web::run<Api>(web::https{...}, web::h3{}, state...)` takes with web::https: the host then
// serves the same route table over QUIC on UDP at the HTTPS port and announces it by
// Alt-Svc on TCP. Every host supplies its part for it in <vtr/web_host/host_h3.hpp>. An
// application that does not include this links no QUIC, QPACK or HTTP/3.
#pragma once

#include <vtr/web/https.hpp>
#include <vtr/web_host/host_h3.hpp>
#include <vtr/web_host/https_h3.hpp>
