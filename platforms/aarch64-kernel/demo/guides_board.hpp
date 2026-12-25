// What the board code of the usage guides asks of a start-up, for the images that boot it: the
// loop, its sleep, and one device's interrupt. Included by one source file of an image.
#pragma once

#include <vtr/devicetree/devicetree.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

// As the guides' examples declare it (hal/raspberry-pi/examples/raspberry_pi_desk.cpp and those
// that show the same three lines): change all of them.
struct board_lines {
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// The example's own code calls it, so it is no inline function.
// NOLINTNEXTLINE(misc-definitions-in-headers)
void board_lines::open(unsigned line) noexcept { vtr::platform::rearm_irq(line); }

struct guide_board {
  vtr::platform::clock clock;
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::platform::idle_source idle;
  interrupt_source interrupts{time};
  vtr::platform::interrupt_lines lines;

  guide_board() { lines.set_sink(&interrupts); }

  // Binds the interrupt of the tree's `compatible` to `line`. False without one, or when it is not
  // the one that the example's library names.
  template <class Interrupt>
  bool bind(const char* compatible, Interrupt expected, unsigned line) {
    bool bound = false;
    const auto& tree = vtr::platform::tree();
    tree.each_compatible(compatible, [&](const vtr::devicetree::node& node) {
      const auto found = tree.interrupt(node, 0);
      bound = found && found->cells[0] == expected.bank && found->cells[1] == expected.number &&
              vtr::platform::bind_irq(interrupts, *found, line);
      return false;
    });
    if (!bound)
      vtr::platform::print("guides: no interrupt for %s\n", compatible);
    return bound;
  }
};
