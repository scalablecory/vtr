// What an application includes to ask for the bulk test services (decision 0104):
// `web::test_services` (<vtr/web_host/options.hpp>), a host option
// `web::run<Api>(web::test_services{}, state...)` takes among the state: TCP discard on port
// 9 and chargen on port 19 beside the table. The UEFI host and the twin supply their part
// for it in <vtr/web_host/host_test_services.hpp>; the Linux host has none yet (including
// this there does not compile). An application that does not include this has none of
// their code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/host_test_services.hpp>
#include <vtr/web_host/options.hpp>
