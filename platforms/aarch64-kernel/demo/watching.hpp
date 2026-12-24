// The hot-plug part of the xHCI demo (xhci_demo.cpp): usb::root_watcher on the controller's root
// ports, while the test's monitor commands put a stick in and pull a keyboard out.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/root_watch.hpp>

namespace demo {

// Says what comes and goes, and reads the first block of a stick.
template <class Host, class Executor>
struct plug_sink {
  using disk_type = vtr::usb::msc::disk<Host, Executor>;

  Host* hc;
  Executor* ex;
  disk_type* disk;
  std::span<std::byte> block; // the controller writes here
  vtr::usb::device stick{};
  vtr::usb::place where{};
  vtr::exec::task_scope reader{*ex};
  unsigned here = 0, gone = 0;
  bool read = false;

  void connected(vtr::usb::place at, const vtr::usb::device& found,
                 std::span<const std::byte> configuration) {
    ++here;
    vtr::platform::print("xhci: port %u: %04x:%04x connected\n", at.port, found.descriptor.vendor,
                         found.descriptor.product);
    const auto storage = vtr::usb::msc::find_storage(configuration);
    if (!storage || reader.live() != 0)
      return;
    stick = found;
    where = at;
    try {
      if (reader.spawn(read_first(*storage)))
        return;
    } catch (const vtr::out_of_space&) { // no frame for read_first
    }
    vtr::platform::print("xhci: no memory to read the stick\n");
  }
  vtr::task<void> disconnected(vtr::usb::place at) {
    ++gone;
    vtr::platform::print("xhci: port %u: disconnected\n", at.port);
    if (at == where)
      co_await reader.join();
  }
  void failed(vtr::usb::place at, vtr::io::error why) {
    vtr::platform::print("xhci: port %u: failed (%d)\n", at.port, static_cast<int>(why));
  }

  vtr::task<void> read_first(vtr::usb::msc::storage_function function) {
    bool threw = false;
    try {
      if (const auto ready = co_await disk->start(stick, function, {}); !ready) {
        vtr::platform::print("xhci: stick start failed (%d)\n", static_cast<int>(ready.error()));
        co_return;
      }
      const auto got = co_await disk->read_blocks(0, 1, vtr::lease::borrow(block));
      read = got.status.has_value();
    } catch (const vtr::failure&) {
      threw = true;
    }
    vtr::platform::print("xhci: the stick's first block %s\n", read    ? "was read"
                                                               : threw ? "was lost"
                                                                       : "was not read");
  }
};

// Watches the ports for up to 30 s, until a stick was read and one device of two is gone. Says
// "xhci: ports watched" once the first device is there. `disk` and `block` are static storage.
template <class Host, class Executor>
vtr::task<bool> watched_ports(Host& hc, Executor& ex, vtr::usb::msc::disk<Host, Executor>& disk,
                              std::span<std::byte> block, vtr::lease scratch) {
  using sink_type = plug_sink<Host, Executor>;
  static std::optional<sink_type> sink;
  static std::optional<vtr::usb::root_watcher<Host, Executor, sink_type>> ports;
  sink.emplace(&hc, &ex, &disk, block);
  ports.emplace(hc, ex, *sink);
  vtr::io::cancel_source stop;
  vtr::exec::task_scope watching(ex);
  watching.spawn(ports->run(scratch, stop.token()));
  bool said = false;
  for (const auto end = ex.now() + vtr::time::seconds(30);
       !(sink->read && sink->gone == 1) && ex.now() < end;) {
    co_await ex.sleep_for(vtr::time::milliseconds(20));
    if (!said && sink->here == 1) {
      said = true;
      vtr::platform::print("xhci: ports watched\n");
    }
  }
  stop.request_cancel();
  co_await watching.join();
  co_await sink->reader.join();
  const auto& s = ports->stats();
  vtr::platform::print("xhci: root watch: %u tries, %u connected, %u gone, %u failed\n", s.tries,
                       s.connects, sink->gone, s.failures);
  co_return sink->read && sink->gone == 1 && s.connects == 2 && s.failures == 0;
}

} // namespace demo
