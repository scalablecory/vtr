// What an application includes to ask for HTTPS (decision 0103): `web::https` and
// `web::tls_credentials` (<vtr/web_host/https.hpp>), a host option (decision 0104) that
// `web::run<Api>(web::https{...}, state...)` takes among the state: the one route table is
// then served on the host's HTTP port and on HTTPS, under one connection budget; without
// credentials (`web::https{}`) on a self-signed certificate the host makes at start, whose
// fingerprint and key pin a table reads through `web::tls_identity`. Every host
// supplies its part for it in <vtr/web_host/host_https.hpp>, as it supplies
// <vtr/web/app.hpp>. An application that does not include this has no TLS code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/host_https.hpp>
#include <vtr/web_host/https.hpp>
