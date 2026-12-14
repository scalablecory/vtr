// What an application includes to ask for HTTPS (decision 0103): `web::https` and
// `web::tls_credentials` (<vtr/web_host/https.hpp>), and the host's
// `web::run<Api>(web::https{...}, state...)`, which serves the one route table on the
// host's HTTP port and on HTTPS, under one connection budget. Every host supplies
// <vtr/web_host/run_https.hpp>, as it supplies <vtr/web/app.hpp>. An application that does
// not include this has no TLS code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/run_https.hpp>
