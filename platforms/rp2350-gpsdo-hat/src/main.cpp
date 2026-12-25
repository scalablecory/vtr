// The GPSDO HAT firmware image's run loop: the board over the chip's own registers and
// the firmware over the board, both in .bss (constructed here, so the image has no static
// constructors), then one polled loop on the single core: the pickers armed and the Pi's
// bytes moved, the converters drained on their INTERRUPTs, the receiver's bytes framed, the
// Pi's commands answered, and each second's end run 0.6 s after the OCXO PPS.
#include <cstddef>
#include <new>

#include <vtr/core/panic.hpp>
#include <vtr/gpsdo_hat/firmware.hpp>
#include <vtr/gpsdo_hat/rp2350_board.hpp>

namespace vtr::gpsdo_hat::image {

using board_t = rp2350_board<mmio_buses>;
using firmware_t = firmware<board_t>;

namespace {
alignas(board_t) std::byte board_storage[sizeof(board_t)];
alignas(firmware_t) std::byte firmware_storage[sizeof(firmware_t)];
} // namespace

[[noreturn]] void run() noexcept {
  const firmware_config config{};
  auto* b = new (board_storage) board_t(config);
  if (!b->init())
    vtr_panic_handler("board init", __FILE__, __LINE__);
  auto* fw = new (firmware_storage) firmware_t(*b, config);
  fw->start();
  for (;;) {
    b->poll();
    fw->service_converters();
    fw->service_receiver();
    fw->service_host();
    if (b->second_due()) {
      const second_report& r = fw->end_second();
      b->show_lock(r.loop.m == gpsdo::mode::lock);
    }
  }
}

} // namespace vtr::gpsdo_hat::image
