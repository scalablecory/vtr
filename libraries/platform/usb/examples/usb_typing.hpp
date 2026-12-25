// What is typed on USB keyboards. usb_typing.cpp runs it on a simulated port, usb_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

// guide: typing
// Gives `put` each character that is typed on any keyboard, in any socket, until `stop`.
template <class Host>
vtr::task<void> typing(Host& host, vtr::exec::executor& time, vtr::buffer_pool& buffers,
                       void (*put)(char), vtr::io::cancel_token stop) {
  vtr::usb::keyboards keys(host, time, buffers);
  vtr::usb::sockets usb(host, time, buffers, keys);
  vtr::io::cancel_source end;
  vtr::exec::task_scope beside(time);
  beside.spawn(usb.run(end.token())); // meets who is plugged in, and tells who is gone

  while (const auto key = co_await keys.pressed(stop))
    if (key->ascii != 0)
      put(key->ascii);

  end.request_cancel();
  co_await beside.join();
  co_await keys.close(); // before `keys` ends
}
// guide: end
