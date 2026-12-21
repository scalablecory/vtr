// What an application includes to have its connections wait for HTTP buffers instead of
// refusing when memory is out (decision 0123): `web::buffer_waits`
// (<vtr/web_host/buffer_waits_option.hpp>, which says what waits, for how long, and what
// does not wake it), a host option `web::run<Api>(web::buffer_waits{}, state...)` takes
// among the state. Each host supplies its part for it in
// <vtr/web_host/host_buffer_waits.hpp>. An application that does not include this has none
// of its code, and its connections are no larger.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/buffer_waits_option.hpp>
#include <vtr/web_host/host_buffer_waits.hpp>
