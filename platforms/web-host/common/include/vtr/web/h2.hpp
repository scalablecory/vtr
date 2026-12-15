// What an application includes to serve HTTP/2 beside HTTP/1.1 on HTTPS (decision 0108 item
// 14): `web::h2` (<vtr/web_host/https_h2.hpp>), a host option that
// `web::run<Api>(web::https{...}, web::h2{}, state...)` takes with web::https: the server
// then offers ALPN "h2" and serves the same route table over both versions. Every host
// supplies its part for it in <vtr/web_host/host_h2.hpp>. An application that does not
// include this links no HTTP/2.
#pragma once

#include <vtr/web/https.hpp>
#include <vtr/web_host/host_h2.hpp>
#include <vtr/web_host/https_h2.hpp>
