// cortex_m::setup on a machine that was set up already (the platform's start did it), with a
// board of VTR_DEMO_LINES interrupt lines: it must panic. A second setup would start the clock
// again, and a line past the interrupt_source's last would panic in its interrupt handler.
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  cortex_m::board board;
  board.time_base = 0x4000'1000; // the platform's timers and clock
  board.deadline = 0x4000'0000;
  board.timer_hz = 20'000'000;
  board.line_irq_base = 5;
  board.line_count = VTR_DEMO_LINES;
  cortex_m::cpu::mask_interrupts();
  cortex_m::setup(board);
  print("setup taken\n");
  return 0;
}
