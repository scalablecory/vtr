// Reads a keyboard in whichever socket somebody plugs it into, for as long as it is there.
#include "pi_bench.hpp"
#include "usb_list.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/usb/hub_watch.hpp>

namespace {

// guide: sink
using vtr::time::milliseconds;

// Takes the first keyboard that comes, and prints what is typed on it. The controller writes into
// `keys` by itself: make one that is never destroyed.
template <class Hub>
struct keyboard_socket {
  using keyboard = vtr::usb::hid::keyboard<typename Hub::host_type, typename Hub::timer_type>;

  Hub& hub;
  vtr::exec::task_scope tasks{hub.timers()};
  vtr::usb::device device{};
  std::optional<keyboard> keys{};
  std::uint8_t used = 0; // the socket, 0 for none
  std::optional<vtr::io::cancel_source> gone{};

  // Something is in a socket. True: it is taken, and disconnected() will say when it goes.
  vtr::task<bool> connected(std::uint8_t socket, vtr::io::cancel_token stop) {
    if (used != 0)
      co_return false;
    vtr::lease scratch = hub.acquire();
    const auto address = static_cast<std::uint8_t>(socket + 1); // the hub has 1
    const auto met = co_await hub.enumerate_port(socket, address, scratch, device, stop);
    if (!met)
      co_return refuse(socket, text(met.error()));
    const auto read =
        co_await vtr::usb::read_configuration(hub.host(), hub.timers(), device, 0, scratch, stop);
    if (!read)
      co_return refuse(socket, text(read.error()));
    const auto found = vtr::usb::hid::find_keyboard(scratch.bytes());
    if (!found)
      co_return refuse(socket, "no keyboard");
    keys.emplace(hub.host(), hub.timers());
    const auto ready = co_await keys->start(device, *found, std::move(scratch), stop);
    if (!ready)
      co_return refuse(socket, text(ready.error()));
    gone.emplace();
    if (!tasks.spawn(use(gone->token())))
      co_return refuse(socket, "no memory");
    used = socket;
    std::printf("socket %u: a keyboard\n", socket);
    co_return true;
  }

  // It was pulled out. When this ends, nothing uses `device` or `keys`.
  vtr::task<void> disconnected(std::uint8_t socket) {
    if (used == 0 || socket != used)
      co_return;
    gone->request_cancel();
    co_await tasks.join();
    used = 0;
    std::printf("socket %u: gone\n", socket);
  }

  static bool refuse(std::uint8_t socket, const char* because) {
    std::printf("socket %u: %s\n", socket, because);
    return false;
  }

  vtr::task<void> use(vtr::io::cancel_token until) {
    while (!until.requested()) {
      try {
        co_await vtr::when_all(keys->run(until), show(until));
      } catch (const vtr::out_of_space&) {
        std::puts("no memory to read the keyboard"); // and again in a second
      }
      co_await hub.timers().sleep_for(milliseconds(1000), until);
    }
  }

  vtr::task<void> show(vtr::io::cancel_token until) {
    while (!until.requested()) {
      while (const auto key = keys->next())
        if (key->pressed && key->ascii != 0)
          std::printf("%c\n", key->ascii);
      co_await hub.timers().sleep_for(milliseconds(10), until);
    }
  }
};
// guide: end

// guide: watch
vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
  static vtr::usb::hub_device hub(on.host, on.executor, on.memory);
  static vtr::usb::device board;
  if (const auto started = co_await start_hub(hub, board); !started) {
    std::printf("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  static keyboard_socket<decltype(hub)> socket{hub};
  static vtr::usb::hub_watcher watcher(hub, socket);
  const auto end = co_await watcher.run(stop);
  if (!stop.requested())
    std::printf("the board's hub: %s\n", text(end));
  co_await socket.disconnected(socket.used); // `stop` leaves the keyboard in use
}
// guide: end

} // namespace

int main() {
  static bench on;
  vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  vtr::usb::testing::storage_model stick;
  if (!on.start())
    return 1;
  // guide: bench
  vtr::io::cancel_source stop;
  on.hub.plug(2, &keyboard);
  on.world.after(milliseconds(1000), [&] { keyboard.type(0x0b); }); // h
  on.world.after(milliseconds(1500), [&] { on.hub.unplug(2); });
  on.world.after(milliseconds(2000), [&] { on.hub.plug(3, &stick); });
  on.world.after(milliseconds(3000), [&] { on.hub.plug(5, &keyboard); });
  on.world.after(milliseconds(4000), [&] { keyboard.type(0x0c); }); // i
  on.world.after(milliseconds(5000), [&] { stop.request_cancel(); });
  on.run(watch(on, stop.token()));
  // guide: end
}
