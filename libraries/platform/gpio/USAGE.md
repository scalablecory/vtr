# gpio: buttons, lamps and lines that change when they like

A lamp is one pin and one write. A button is harder. It is pressed when nobody looks, its
contacts bounce, and a loop that asks it all day leaves no time for anything else. Here a
task sleeps in `co_await door.wait_edge()` until the pin has moved, and a change that came
while the task was busy is kept for the next wait.

The same task runs on simulated pins in a test and on the pins of a board.

## A first program

A lamp is on while a door is open:

<!-- example: examples/gpio_first.cpp -->
```cpp
// A lamp that is on while a door is open, on simulated pins.
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/sim.hpp>

namespace gpio = vtr::gpio;

// The switch in the door's frame pulls its pin low while the door is open.
vtr::task<void> light(gpio::edge_input auto& door, gpio::digital_output auto& lamp) {
  if (!door.arm(gpio::edge::both))
    co_return;
  do
    lamp.write(!door.read());
  while (co_await door.wait_edge()); // sleeps until the door moves
}

int main() {
  gpio::sim::bank<32> pins;
  auto door = pins.take_input(4, gpio::pull::up); // high unless something pulls it low
  auto lamp = pins.take_output(17, false);
  if (!door || !lamp)
    return 1;
  vtr::start_detached(light(*door, *lamp));
  std::printf("lamp %s\n", pins.level(17) ? "on" : "off");

  for (const bool open : {true, false, true}) {
    pins.drive(4, !open); // the bench moves the door
    pins.poll();          // and the task runs
    std::printf("door %s: lamp %s\n", open ? "open" : "closed", pins.level(17) ? "on" : "off");
  }
  door->disarm(); // ends the task's wait
  pins.poll();
}
```

<!-- output: examples/gpio_first.out -->
```text
lamp off
door open: lamp on
door closed: lamp off
door open: lamp on
```

A `bank` is a block of pins, and `take_input` and `take_output` hand out one of them. The
pin is yours until the variable ends. Then it goes back to the bank, and on a board an
output lets go of its wire, so keep the variable for as long as the lamp should be lit.
The bank must outlive its pins.

**An edge says that the pin moved, not where it is.** Several changes between two waits
arrive as one. So the task arms the pin first, then reads the level after each wait, and
never counts edges. `poll()` is what wakes it. Link `vtr::gpio`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Switch a lamp with a push button

One press closes the contacts many times within a few milliseconds. This waits until
nothing has moved for 20 ms, then looks once:

<!-- example: examples/gpio_lamp.hpp#lamp -->
```cpp
// The button connects its pin to ground, so pressed is low. Its contacts bounce: one press
// is a burst of edges. Returns the error that ended it, which is `canceled` when `stop` was
// requested.
vtr::task<vtr::gpio::error> lamp_switch(vtr::exec::executor& time,
                                        vtr::gpio::edge_input auto& button,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop) {
  if (const auto armed = button.arm(vtr::gpio::edge::both); !armed)
    co_return armed.error();
  bool on = false, was_pressed = false;
  for (;;) {
    if (const auto moved = co_await button.wait_edge(stop); !moved)
      co_return moved.error();
    for (bool quiet = false; !quiet && !stop.requested();) { // until 20 ms without an edge
      vtr::io::cancel_source over;
      const vtr::exec::executor::deadline end(time, over, time.now() + vtr::time::milliseconds(20));
      const auto again = co_await button.wait_edge(over.token());
      quiet = !again;
    }
    const bool pressed = !button.read();
    if (pressed && !was_pressed) {
      on = !on;
      lamp.write(on);
    }
    was_pressed = pressed;
  }
}
```

The task takes any pin that has edges, and anything with a `write(bool)`. It needs a clock
for its 20 ms, and gets one from an [executor](../../io/executor/README.md).
`exec::run(executor, task, world, pins)` runs it until it ends. For two buttons, one task
spawns both in an `exec::task_scope` and awaits its `join()`, as [the usb
guide](../usb/USAGE.md) does.

A wait allocates nothing. Each call of a task takes its frame from the heap, here once for
the life of the program.

`stop` ends the wait from outside. `wait_edge` then returns `canceled`.

## Wait for a chip, but not for ever

Many chips have a wire that they hold low while they have something for you. That is a
level, not an edge: it may have been low before you came. `wait_level` returns at once if
it is:

<!-- example: examples/gpio_ready.cpp#ready -->
```cpp
// True once the chip holds the line low, false when it does not within `limit`, or why this
// pin cannot be waited for.
vtr::task<gpio::result<bool>> ready(vtr::exec::executor& time, gpio::level_input auto& line,
                                    vtr::time::duration limit) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(time, stop, time.now() + limit);
  const auto low = co_await line.wait_level(false, stop.token());
  if (!low && low.error() != gpio::error::canceled)
    co_return std::unexpected(low.error());
  co_return low || !line.read(); // it may have come together with the limit
}
```

<!-- output: examples/gpio_ready.out -->
```text
  0 ms: a value
 30 ms: a value
130 ms: nothing
pin 2 is taken
there is no pin 8
```

The first value was there before the task asked, the second came after 30 ms, and the
third never. The last two lines are in "When it goes wrong". When the limit and the value
come together, the wait may say `canceled`, so the task looks at the line once more.

With an edge instead, the first value would be missed. The chip lowered its line before
the pin was armed, and does not lower it again until somebody reads it.

## Put it on a board

`lamp_switch` as it is, on a Raspberry Pi 3 with no operating system. **The numbers are
those of the chip, not of the header**, where pin 4 has 5 V. GPIO 4 is header pin 7, and
GPIO 17 is header pin 11:

- the button between header pins 7 and 9, which is ground;
- an LED with a resistor of about 330 ohms between header pins 11 and 14, which is ground.

<!-- example: examples/gpio_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> keep(vtr::task<vtr::gpio::error> work, vtr::gpio::error& out_end) {
  out_end = co_await std::move(work);
}

// Runs until `stop` is requested, or returns why it cannot.
vtr::gpio::error lamp_on_pi(vtr::io::cancel_token stop) {
  pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);
  if (!button || !lamp)
    return vtr::gpio::error::in_use;

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  for (const bool level : {true, false}) { // a pin that is shorted does not follow
    lamp->write(level);
    const auto settled = clock.now() + vtr::time::microseconds(10);
    while (clock.now() < settled)
      ;
    if (lamp->read() != level)
      return vtr::gpio::error::fault;
  }
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  no_sleep idle;
  auto end = vtr::gpio::error::fault;
  vtr::exec::run(executor, keep(lamp_switch(executor, *button, *lamp, stop), end), idle, pins);
  return end;
}
```

The pins of a Pi take 3.3 V, and 5 V breaks them. One can light an LED and no more: a
bulb, a relay or a motor needs a transistor in between. `take_output<17>` has the number
in its type: the compiler refuses a pin that the chip does not have, and a write is one
store.

Your start-up maps the memory from 0x3f00'0000 on as device memory and calls this, as [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) does. Link
`vtr::bcm2835` and `vtr::executor` too. **Make one bank for the whole program** and pass
it on: a second one knows nothing of the first one's pins, and hands them out again.
`exec::run` takes more than one controller, `run(executor, task, idle, pins, timer)`, so a
button and a fan can share a loop.

QEMU has a model of this board, but nothing can press a button there. Its test runs this
function as far as the wait: it takes both pins, sees that the lamp's pin follows, arms
the button and is told to stop.

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
guides: gpio: the lamp follows
```

The driver's edges are tested against a model of its registers, not on a real Pi. A pin of
a Pi can have edges or `wait_level`, not both at once, and the bank for levels is
`pi::gpio_bank<registers, true, true>`. The pins of a Pi 5 are in
[hal/rp1](../../../hal/rp1/README.md). There is no bank for the pins that Linux gives a
program (`/dev/gpiochip0`).

## When it goes wrong

Nothing here throws. A pin is refused when you take it:

<!-- example: examples/gpio_ready.cpp#claims -->
```cpp
const auto again = pins.take_input(2);
std::puts(!again && again.error() == gpio::error::in_use ? "pin 2 is taken" : "?");
const auto outside = pins.take_output(8, false);
std::puts(!outside && outside.error() == gpio::error::invalid_argument ? "there is no pin 8"
                                                                       : "?");
```

`arm` returns `unsupported` for a pin that has no edges, or not together with a level.
And a wait returns a `gpio::error`:

- `canceled`: its `stop` was requested.
- `disarmed`: somebody called `disarm()` meanwhile. The first program ends that way.
- `not_armed`: `arm` was not called, or refused.
- `busy`: another task waits on this pin already.
- `unsupported`: the pin cannot wait for a level, or has edges armed.

What no error tells you: a wire that is off. An input with nothing on it reads whatever it
likes, so give it a pull: `take_input(4, gpio::pull::up)`.

## Testing your program

The bench is a bank whose wires the test moves, and time that passes only when the test
says so. Include `vtr/exec/executor.hpp`, `vtr/exec/event_loop.hpp` and
`vtr/sim/world.hpp`, and link `vtr::simulation`:

<!-- example: examples/gpio_lamp.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor executor{vtr::time::clock_ref(clock)};
gpio::sim::bank<32> pins;
auto button = pins.take_input(4, gpio::pull::up);
if (!button)
  return 1;

// A finger: contact at 100 ms, off again at 400, and each time four bounces.
const auto press = [&](int at, int until) {
  for (int bounce = 0; bounce <= 4; ++bounce) {
    world.after(milliseconds(at + 2 * bounce), [&] { pins.drive(4, false); });
    world.after(milliseconds(until + 2 * bounce), [&] { pins.drive(4, true); });
    if (bounce < 4) {
      world.after(milliseconds(at + 2 * bounce + 1), [&] { pins.drive(4, true); });
      world.after(milliseconds(until + 2 * bounce + 1), [&] { pins.drive(4, false); });
    }
  }
};
press(100, 400);
press(700, 750);
world.after(milliseconds(900), [&] { pins.stick(4, false); }); // a short to ground
```

<!-- example: examples/gpio_lamp.cpp#run -->
```cpp
vtr::io::cancel_source stop;
world.after(milliseconds(2000), [&] { stop.request_cancel(); });
shown_lamp lamp{executor};
vtr::exec::run(executor, show_end(lamp_switch(executor, *button, lamp, stop.token())), world,
               pins);
```

<!-- output: examples/gpio_lamp.out -->
```text
 128 ms: on
 728 ms: off
 920 ms: on
stopped
```

Two seconds pass in no time. The two presses had ten edges each, and the short to ground
is one press more, which is all that a program can know about it. A pin can also lose its
interrupts (`lose_interrupts`) or have none (`no_edges`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The tasks read well, and they run on the pins of two chips and in a test without a
change. A program still brings its own debouncing, and its own way to run a task.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (bool quiet = false; !quiet && !stop.requested();) { // until 20 ms without an edge`
  breaks 4: every button needs this, and each program writes it again. Wanted:
  `gpio::button button(pin, time);` and `co_await button.pressed()`.
- `const vtr::exec::executor::deadline end(time, stop, time.now() + limit);` breaks 1: a
  wait with a limit takes a source, a deadline and a look at the error. Wanted:
  `co_await line.wait_level(false, 100ms)`.
- `vtr::task<void> keep(vtr::task<vtr::gpio::error> work, vtr::gpio::error& out_end) {`
  breaks 1: a result can leave a task only through a task that stores it. Wanted:
  `const auto end = exec::run(executor, lamp_switch(...), idle, pins);`.
- `struct no_sleep { // the loop asks again and again` breaks 1: a board with nothing to
  sleep on needs a type for it. Wanted: `exec::run` without it.
- `std::puts(end == gpio::error::canceled ? "stopped" : "failed");` breaks 2: the errors
  have names in the source and no text. Wanted: `describe(end)`.
- Held by the release check: `vtr/gpio/gpio.hpp pad_config`, `tests/asm_probe.cpp`.
