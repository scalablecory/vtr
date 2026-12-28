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

One press closes the contacts many times within a few milliseconds. A `gpio::button` waits
until the pin has been at rest for 20 ms, and counts it once, however long it lasts:

<!-- example: examples/gpio_lamp.hpp#lamp -->
```cpp
// The button connects its pin to ground. Returns why it ended: `canceled` when `stop` was
// requested, `unsupported` for a pin that cannot be waited for.
vtr::task<vtr::gpio::error> lamp_switch(vtr::io::timer_service auto& time,
                                        vtr::gpio::edge_input auto& pin,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop = {}) {
  vtr::gpio::button button(pin, time);
  for (bool on = true;; on = !on) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    lamp.write(on);
  }
}
```

**A press that came and went while nobody waited is lost**, unlike an edge. A lamp whose
task was busy for a second should not switch three times afterwards. If every press
matters, let a task do nothing but wait for them.

The button arms its pin itself. One that is high when pressed is
`gpio::button button(pin, time, gpio::pressed_is::high)`. The task takes any pin that has
edges, and anything with a `write(bool)`. The 20 ms need a clock, which an
[executor](../../io/executor/README.md) has: `exec::run(time, task, world, pins)` runs the
task and gives back what it returned. For two buttons, one task spawns both in an
`exec::task_scope` and awaits its `join()`, as [the usb guide](../usb/USAGE.md) does.

Each call of a task takes a frame from the heap until it ends. The waits for a pin or a
button take nothing.

`stop` ends the wait from outside. `pressed` then returns `canceled`.

## Tell a long press from a short one

`released` waits until the button is up again. With a limit it says which press it was:

<!-- example: examples/gpio_dimmer.cpp#dimmer -->
```cpp
// `show` is told how bright the lamp is to be, 0 to 3. Returns why it ended.
vtr::task<gpio::error> dimmer(io::timer_service auto& time, gpio::edge_input auto& pin, auto& show,
                              io::cancel_token stop) {
  gpio::button button(pin, time);
  for (int level = 0;;) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    const auto up = co_await io::within(time, milliseconds(800), stop,
                                        [&](auto end) { return button.released(end); });
    if (!up && up.error() != gpio::error::timed_out)
      co_return up.error();
    level = up ? level % 3 + 1 : 0; // held for longer: off
    show(level);
  }
}
```

<!-- output: examples/gpio_dimmer.out -->
```text
 220 ms: 1 of 3
 620 ms: 2 of 3
1820 ms: 0 of 3
4120 ms: 1 of 3
canceled
```

The lamp goes out while the finger is still on the button, because the limit ends the wait
and not the finger. The next `pressed` waits for a new press, not for the end of this one.

## Wait for a chip, but not for ever

Many chips have a wire that they hold low while they have something for you. That is a
level, not an edge: it may have been low before you came. `wait_level` returns at once if
it is. `io::within` gives it a limit, as it does to any call that takes a `stop`:

<!-- example: examples/gpio_ready.cpp#ready -->
```cpp
// Waits until the chip holds the line low, for 100 ms at most: `timed_out` when it did not.
vtr::task<gpio::result<void>> ready(vtr::io::timer_service auto& time,
                                    gpio::level_input auto& line) {
  co_return co_await vtr::io::within(time, vtr::time::milliseconds(100),
                                     [&](auto stop) { return line.wait_level(false, stop); });
}
```

<!-- output: examples/gpio_ready.out -->
```text
  0 ms: a value
 30 ms: a value
130 ms: the time that the program gave it was over
pin 2: another part of the program has this pin
pin 8: there is no such pin, or the request is not a valid one
```

The first value was there before the task asked, the second came after 30 ms, and the
third never. The last two lines are in "When it goes wrong". When the limit and the value
come together, the answer may still be `timed_out`: read the pin once more if that
matters.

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
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  return vtr::exec::run(time, lamp_switch(time, *button, *lamp, stop), pins);
}
```

The pins of a Pi take 3.3 V, and 5 V breaks them. One can light an LED and no more: a
bulb, a relay or a motor needs a transistor in between. **For a heater or a motor, put a
resistor on the board that pulls the transistor's input to its safe side**: after power-on
no program drives the pin yet, and nothing else holds it. `take_output<17>` has the number
in its type: the compiler refuses a pin that the chip does not have, and a write is one
store.

Your start-up maps the memory from 0x3f00'0000 on as device memory and calls this, as [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) does. Link `vtr::bcm2835`
and `vtr::executor` too. **Make one bank for the whole program** and pass it on: a second
one knows nothing of the first one's pins, and hands them out again. `exec::run` takes
more than one controller, `run(time, task, pins, timer)`, so a button and a fan can share
a loop.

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
[hal/rp1](../../../hal/rp1/README.md), and those of a Raspberry Pi Pico 2 in
[rp2350's guide](../../../hal/rp2350/USAGE.md#two-tasks-at-once). There is no bank for the
pins that Linux gives a program (`/dev/gpiochip0`).

## When it goes wrong

Nothing here throws. A pin is refused when you take it:

<!-- example: examples/gpio_ready.cpp#claims -->
```cpp
if (const auto again = pins.take_input(2); !again)
  std::printf("pin 2: %s\n", describe(again.error()));
if (const auto outside = pins.take_output(8, false); !outside)
  std::printf("pin 8: %s\n", describe(outside.error()));
```

`arm` returns `unsupported` for a pin that has no edges, or not together with a level.
And a wait returns a `gpio::error`. `describe` has a text for each to show, and they mean:

- `canceled`: its `stop` was requested.
- `disarmed`: somebody called `disarm()` meanwhile. The first program ends that way.
- `timed_out`: the limit of an `io::within` passed.
- `not_armed`: `arm` was not called, or refused.
- `busy`: another task waits on this pin already.
- `unsupported`: the pin cannot wait for a level, or has edges armed.

What no error tells you: a wire that is off. An input with nothing on it reads whatever it
likes, so give it a pull: `take_input(4, gpio::pull::up)`.

## Testing your program

The bench is a bank whose wires the test moves, and time that passes only when the test
says so. Include `vtr/exec/run.hpp`, `vtr/gpio/sim.hpp` and `vtr/sim/world.hpp`, and link
`vtr::executor` and `vtr::simulation`:

<!-- example: examples/gpio_lamp.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
gpio::sim::bank<32> pins;
auto button = pins.take_input(4, gpio::pull::up);
if (!button)
  return 1;

// A finger: the contacts close and open for 8 ms each time, and the button is down between.
const auto press = [&](int at, int until) {
  for (int i = 0; i <= 8; ++i) {
    world.after(milliseconds(at + i), [&pins, up = i % 2 != 0] { pins.drive(4, up); });
    world.after(milliseconds(until + i), [&pins, up = i % 2 == 0] { pins.drive(4, up); });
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
shown_lamp lamp{time};
const gpio::error why =
    vtr::exec::run(time, lamp_switch(time, *button, lamp, stop.token()), world, pins);
std::puts(describe(why));
```

<!-- output: examples/gpio_lamp.out -->
```text
 128 ms: on
 728 ms: off
 920 ms: on
canceled
```

Two seconds pass in no time. The two presses had 18 edges each, and the short to ground
is one press more, which is all that a program can know about it. A pin can also lose its
interrupts (`lose_interrupts`) or have none (`no_edges`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A button is a line, and so is a wait with a limit. The tasks run on the pins of two chips
and in a test without a change.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges`
  breaks 1: a bare `true` says what the pins can do. Wanted: a bank whose pins have edges
  when a program waits for one, as those of the Pico 2 do.
- Held by the release check: `vtr/gpio/gpio.hpp pad_config`, `tests/asm_probe.cpp`.
