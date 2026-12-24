# 0246: A device that starts in one call, and says why when it does not

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (batch 15)
- Governs: `hal/e1000/`, `hal/nvme/`, `hal/xhci/`, `hal/dwc2/`, `hal/sdhci/`,
  `hal/lan95xx/`, `libraries/platform/usb/`, `libraries/platform/pci/`,
  `libraries/io/executor/`, `libraries/io/async-io/`, hal/raspberry-pi/ (new)

## Context

The drivers were made for the project's own images. A person with a PC or a Raspberry Pi
and one of these devices writes this today, by the guides of 12l:

- **The parts of a device, by hand**: registers, DMA domain, rings, pool and driver, in
  the one order in which they may be destroyed. `pc_card`, `pc_drive` and `vm_card` are
  three copies of it.
- **A guard for a disk.** No request to an NVMe drive has a limit. The start has one, in
  register reads: about 4 s by an estimate, where a drive may ask for up to 127 s
  (CAP.TO). So a slow drive is refused, and a mute one holds the only core meanwhile.
- **The board, from its manual**: five addresses, a pin group, a power domain, a clock,
  the DMA offset. A program that leaves out `bcm2835_emmc` runs in QEMU and may lose a
  write on the board, and nothing says so.
- **USB as the specification has it**: a hub that is enumerated and started, addresses to
  give out, a sink of 60 lines for one keyboard. A stick behind a hub is another program
  than a stick in the port.
- **`no_sleep`.** The examples for a machine, but for `e1000`'s, keep the processor at
  full speed.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. What binds is the owner's: allocation succeeds until the
machine runs out, a limit belongs on the work that is let in, and what is not used costs
nothing (`INTENT.md`).

The target programs are written out in full, before the library:

| | |
|---|---|
| `hal/nvme/examples/nvme_target.cpp` | what is on each drive of a PC, one of them mute |
| `hal/e1000/examples/e1000_target.cpp` | a cable that comes and goes |
| `libraries/platform/usb/examples/usb_target.hpp` | any keyboard, any stick, any socket |
| `hal/xhci/examples/xhci_target.cpp` | the same on a PC, with the bench |
| `hal/dwc2/examples/dwc2_target.cpp` | the same on a Raspberry Pi 3B |
| `hal/sdhci/examples/sdhci_target.cpp` | a log on the card in a Pi's slot |
| `hal/lan95xx/examples/lan95xx_target.cpp` | a Pi's network and keyboards at once |

## What others do

Read on 2026-12-24; nothing is copied. Where a page did not have the matter, it is not
claimed.

| | what it does | taken | not taken |
|---|---|---|---|
| Linux's driver core (Documentation/driver-api/driver-model/driver.rst) | `probe()` binds a driver to a device or gives an error, and then has to let go of everything; `remove()` asks whether the device is still there | a start that fails leaves nothing behind; the end of a device is one path, whether it was asked for or not | the registry that matches drivers to devices at run time, and trying a start again later because another device was not ready: the program names its devices in order |
| Linux's NVMe driver (drivers/nvme/host/core.c, pci.c) | waits for the drive as long as CAP.TO says, 1 to 2 ms between two looks; 30 s for a request; at the limit it first looks for an answer whose interrupt was missed, then aborts the command, then resets the controller | the drive's own limit, the sleep between looks, 30 s, the look before the verdict | the abort: it is a second thing that may go unanswered. And starting again by itself, see item 6 |
| Embassy (its book, `with_timeout`) | `init` gives a struct of the chip's parts, each to be had once; a driver's constructor takes the proof that its interrupt is bound; at a limit the future is dropped | the board as one object that hands out its parts; the interrupt as an argument of the start | the proof at compile time: our interrupts are bound by the platform at run time. Dropping an operation: the device may still write to its buffer, so we cancel and wait |
| TinyUSB (src/host/usbh.c) | hubs are a driver of its own inside; it chooses the addresses; its class drivers are asked in turn whether they take an interface, the program's first; one enumeration at a time | all four | tables whose sizes are fixed at compile time (`CFG_TUH_DEVICE_MAX`), and callbacks found by a global name |
| Zephyr (its driver documentation) | devices from the device tree start before `main`, by level and priority; one can be left for the program to start | the word for it: a device starts when the program says so | the order by numbers, and a start whose failure the program finds later |

## Alternatives

- **A Pi's parts in `hal/bcm2835`**, the wish in 12m. That is the chip's library, and a
  program that blinks a lamp would then depend on USB, SD, a network chip and their tests.
  The examples of `dwc2`, `sdhci` and `lan95xx` use `bcm2835`, so it would depend on
  libraries that depend on it. A Pi is a board: its parts get a component of their own
  (item 15).
- **One class template for every device of a PC** (`pci::started<driver>`). The three
  differ in what they need: a pool, a clock, a chip. Its parameters would be longer than
  the three.
- **The memory in the object** (the wish for `nvme` and `e1000`). 45 KB is too much for a
  stack, and it is there whether a drive was found or not. `xhci` takes pages when it
  starts.
- **A timer for each request**: 32 timers to arm and disarm on the hot path, for a limit
  that never comes. Item 5 compares one time instead.
- **A task that watches the disk** (the guides' `guard`). It has to be started beside
  everything that uses the disk, and who forgets it has no limit.
- **A limit from outside, `io::within`.** It cancels, and a cancelled request to a drive
  ends when the drive answers. For a mute drive that is never.
- **`usb::start_hub(host, time)`, `hub.meet(socket)`, `controller.meet(port)`**, three
  wishes of mine. Each makes one step shorter and leaves the steps with the program: which
  hub, which socket, when again. A person has a keyboard, not a hub (items 9 to 14).

## Decision

### Shared rules

- **1. `start(...)` starts a device, whole or not at all.** It throws when it cannot, and
  then holds no memory and the device does no DMA. The same object may start again, on the
  same device or another. Destroying it stops the device. The present `init` stays, for a
  program that brings its own memory, registers or polls.
- **2. The error answers a person's first question**, the same way for each device.
  `e.what()` has the sentence, from a `describe` beside each driver's `init_error`.

  | what is wrong | `e.code()` | for example |
  |---|---|---|
  | nobody there | `not_connected` | "this machine has no card of this kind"; registers that read all ones |
  | there, and does not answer | `timed_out` | "the drive is there and does not get ready in the time that it asked for" |
  | answers, and cannot be used | `unsupported` | "the drive's blocks carry extra bytes, which this driver cannot use: format it without" |
  | answers that it is broken | `io_failure` | "the drive reports a failure of its own" |
  | no memory for its rings | `no_space`, as `out_of_space` | |

- **3. The interrupt is an argument of the start** on a PC: `{.interrupt = line}`, the
  message that the platform gives. The driver chooses the vector and programs MSI-X, or
  MSI where there is no MSI-X. A device that can send neither is `unsupported`: a program
  that asked to sleep would sleep for good. Without the argument the program polls, as
  today. The loop needs nothing more, since it polls each device after any interrupt.
- **4. `exec::serve(interrupts, line, device, stop)`**, a task in a header of its own, for
  a line that the device holds until it is served, as all of a Pi's are. It waits for the
  line and polls the device, and the wait opens the line again (decision 0237). The web
  app on a Pi and each demo for a board have this loop today. It is one coroutine, for as
  long as the program runs.

### A PC

- **5. `nvme::drive drive(pc, time)`** and `co_await drive.start(place, {...})`. `pc` is a
  `pci::host`: the way to the configuration space, the bridge, the mapping of registers
  and the DMA domain, which a platform hands out as one. `pc.all(nvme::is_drive)` goes
  through the places, and `pc.first(...)` gives one or none; a start with none is "nobody
  there".
  - The start waits as long as the drive's CAP.TO says and sleeps 1 ms between two looks,
    so the rest of the program goes on. The admin commands have the request's limit.
    `init` and `start` go through one table of steps, so there is one bring-up to test.
  - **Each request has a limit, `.time_limit`, 30 s unless said otherwise.** It counts
    from the submission. The driver keeps one time for each of its 32 places, and tells
    the loop when to look next (`next_deadline`), so nothing is armed. At the limit it
    first takes what has arrived. If the request is still out, the drive is switched off
    and its DMA ended at the PCI function, without the seconds that `shutdown()` may wait
    for it. Every request in flight ends with `timed_out`, the later ones with `closed`.
  - While requests are out it also reads the status once a second, so a drive that was
    pulled out or reports a fatal error ends them after a second and not after 30.
- **6. The drive does not start again by itself.** Only what is above knows what it had
  written. `find_medium()`, the name that `usb::msc::disk` has, starts it again if it was
  switched off, and does nothing else. So `fat::drive` of decision 0245 recovers without a
  line of its own. Writes that no flush had confirmed when it was switched off may be
  lost, and the next `flush()` fails once to say so, as `usb::msc::disk` does and decision
  0241 expects. What ends that promise: that flush, or the end of the object.
- **7. `e1000::card<Chip, Pc> card(pc, buffers)`** and
  `card.start(place, {.interrupt = line})`. It is no coroutine: the chip is reset within
  microseconds, by a clock instead of a count of reads, and a chip that is broken holds
  the core for a second at most. There is no limit on a receive: nobody says when a frame
  should come. **`xhci::controller usb(pc)`** and
  `usb.start(place, time, {.interrupt = line})` follow the same rules. Its waits have
  their bounds by a clock today, 1 s each at most, and stay.
- **8. `co_await io::link_change(card, time, stop)`** gives the new state of the cable,
  for every card with `link_changed()`: `e1000`, `virtio`, `lan95xx` and `usb`'s ECM
  adapter. It looks four times a second and names no interrupt, because two of the four
  have none for it. A card that is gone ends it with a throw. `cadence` has its cable from
  `phy` and is not one of them yet.

### USB as a person thinks of it

- **9. `usb::sockets usb(host, time, buffers, takers...)`** and one task, `usb.run(stop)`.
  It tells of every device in every socket of `host`, directly or behind hubs, on any
  controller that `root_watcher` takes: `xhci` and `dwc2` alike.
- **10. Each new device is offered to the takers in order**, and the first whose
  `connected(place, device, configuration)` returns true has it. One that returns nothing
  is only told. `disconnected(place)` ends when the taker uses the device no more, and
  until then its address is given to nobody. `failed(place, why)` is optional. A program's
  own class with these functions stands beside the library's.
- **11. A hub that no taker wants is started by the library.** It has a task whose frame
  holds the hub, its watcher and its device, from the frame allocator, for as long as it
  is plugged in; there is no number of hubs to configure. A hub behind a hub is the same
  again. So `hub_watcher` gets the root watcher's kind of sink through an adapter that
  enumerates, which closes the open item under `usb::root_watcher`. The address is the
  highest free one of the shared bus.
- **12. A device that is mute behind a hub** has the root's two tries: 1 s for all of the
  first, then USB's 5 s for each request. The second does not give way to other sockets of
  that hub, which wait for it; those of other hubs go on once it has let go of address 0.
  The numbers are to be measured before this is final (Evidence).
- **13. `usb::keyboards keys(host, time, buffers)`** takes every keyboard, and
  `co_await keys.pressed(stop)` gives the next key of any of them, with its place. Keys
  wait in one queue of 32, and a full one drops the newest and counts it. Each keyboard's
  report is read into a buffer of the pool, not into the object as `hid::keyboard` does
  today: a controller that does not let go of it keeps a buffer and not somebody's freed
  memory.
- **14. `usb::stick stick(host, time)`** is a block device that is whichever stick is
  plugged in: the first that comes, and when that one is gone, the next. A second object
  takes a second stick. `connected` only notes the device, and `find_medium()` starts it,
  so nothing is asked of a stick that nobody reads. With none plugged in `find_medium()`
  gives `not_connected` at once. Another stick is a new medium: requests fail until
  `find_medium()`. A request that runs when the stick goes ends with `not_connected`.

### A Raspberry Pi

- **15. A new component `raspberry-pi`** in `hal/`, namespace `vtr::raspberry_pi`.
  `pi::board` has what belongs to the whole board: the registers' and the DMA's offsets
  (`pi::pi3`), the one connection to the firmware, and the memory as the devices see it.
  It is made with the processor's memory type, so it names no assembly. The start-up maps
  the registers and binds the interrupts, whose numbers have names (`pi::usb_interrupt`).
  The first start asks the firmware which board this is, and refuses another one by its
  name.
- **16. `pi::card_slot slot(board)`** is `sdhci`'s host with the wait that this chip needs
  in its type, so nobody can leave it out. Its start sets the pins and asks the firmware
  for the clock. `sd::card` takes it like any other.
- **17. `pi::usb_port usb(board)`** is `dwc2`'s host with split transactions, for the
  keyboards that need them. Its start switches the port on.
- **18. `pi::network_socket network(usb, board, time, buffers)`** is a taker of item 9 and
  a packet device: `lan95xx`'s driver with the address that the firmware has for this Pi.
  It starts the chip whenever it appears, and tries again each second when that fails.
  After three failures in a row it asks `usb::sockets` to reset the port. So the network
  and the keyboards share the hub. Today's `hub_path` has the hub to itself,
  and stays for `web_app_rpi_3b_lan`, whose image does not change.

### What each call costs

| | allocates | a coroutine | throws or returns |
|---|---|---|---|
| `drive.start`, `find_medium` | 45 KB of pages, once; given back by `shutdown()` | one each | item 2 |
| `drive.read_blocks` and the others | nothing | no | as today, and `timed_out` |
| `card.start` | 8 KB of pages, and 255 buffers of the pool | no | item 2; `no_buffer_space` |
| `controller.start` | as `xhci`'s `init`: some pages, by what the controller asks | no | item 2 |
| `io::link_change` | nothing | one, until the change | `canceled` returned; the card's failure thrown |
| `exec::serve` | nothing | one, for good | nothing |
| `usb.run` | one buffer while it runs; for each hub its frame and one buffer | one, and one for each hub | nothing; a taker's own throw comes out |
| `keys.pressed` | nothing; for each keyboard its task's frame and one buffer | no | `canceled` returned |
| `stick.find_medium` | nothing | one, over the disk's | `io::result`, as `usb::msc::disk` |
| `board`, `card_slot.start`, `usb_port.start` | nothing | no | item 2; the firmware's |
| `network.run` | as `lan95xx`'s start | one | nothing |

A hub's frame will be large: `hub_watcher` alone has 1.3 KB (Clang) or 1.6 KB (GCC) while
it waits. The limit to hold is 3 KB for a hub that waits, with the steps that are rare in
`noinline` coroutines. That is an aim, not a measurement.

### Side by side

| | `nvme::drive` | `e1000::card` | `xhci::controller` | `usb::sockets` with its takers | `pi::card_slot` | `pi::network_socket` |
|---|---|---|---|---|---|---|
| nobody there | `start`: `not_connected` | the same | the same | nothing is told; `stick`: `not_connected` | the slot starts; the card's `init` says it | `try_transmit` throws `not_connected`; the task goes on looking |
| pulled out in the middle | requests end with `io_failure` within 1 s | `receive` waits until `link_change` or a send looks; then `io_failure` | transfers end with `closed`, and it stays `wedged()`: its buffers are not given back | requests end, then `disconnected`; the next stick is a new medium | the request fails, by the card's own limits | `receive` throws; it starts again when it is back |
| a reset | `start` or `find_medium()`; a lost write is told by the next flush | `start`; what was in the rings is gone | `start`; every device is told as gone and met anew | a port that is reset is a device that goes and comes | `slot.start()`, then the card's `init` | as pulled out |
| a limit that expires | switched off; `timed_out` | none on a receive | `closed` for all after 5 s without an answer to a command, as today | `timed_out` for that request; a mute device `failed` | the card's, as today | the start is tried again |
| a stop | `shutdown()`: requests end with `closed`, the cache is written back | `shutdown()`: `closed`, the buffers are back | `shutdown()`: `closed` | `stop`: the hubs' tasks end; devices stay as they are and nobody is told | `shutdown()`: `closed` | `stop`: the chip is detached |

### Interrupts and models in the examples

- **19. The seven models move to `testing/`** of their components (`cadence`, `dwc2`,
  `e1000`, `lan95xx`, `nvme`, `sdhci`, `xhci`), each as a pure move first. `nvme`, `e1000`
  and `xhci` get a simulated PC, which stands where `pci::host` does, so that a program's
  own task and its `start` run on the bench as they are.
- **20. No example has a `no_sleep` any more.** Those on a bench use `exec::run` (decision
  0243), and those for a machine an interrupt.

## The cut

Each step is whole by itself, and the batch can end after any of them.

1. The models' moves; `describe` for the seven `init_error`s; `valid()` for the three
   configurations that the release check holds (`e1000`, `nvme`, `cadence`).
2. `usb::sockets` with hubs, and `usb::stick`. This comes before the PC because the
   storage worker waits for it.
3. `pci::host`, `nvme::drive` with its limit, `exec::serve`.
4. `e1000::card`, `io::link_change`, `xhci::controller`.
5. `usb::keyboards`.
6. `raspberry-pi` with the board, the card slot and the USB port.
7. `pi::network_socket`. **If the batch is too full, this is the step to leave**: it needs
   a port reset that a taker asks for, which nothing has today.

### Not now

| | what it would take | who decides |
|---|---|---|
| the time limit for `virtio`'s disk | the same as item 5. That driver is in hello-web's image, which must not grow in this batch | the lead, with hello-web's owner |
| `block::load`, `write_blocks` from a span | they are for every block device, so they belong to `block` | the storage worker, or the lead |
| an ECM adapter as a taker | the Pi's network socket, with a finder that reads all configurations: some adapters have ECM in the second | the lead, after step 7 |
| `cadence`: the wait for the cable with the transmit clock, the GEM without coherent memory, a line from a serial port | three things, of which only the first is like the others here | the lead |
| a Pi 4 or 5 in `raspberry-pi` | their USB is behind PCI Express, their memory is not coherent for it | phase 15's |
| a card reader that says when a card comes | decision 0245 looks at each call, and does without | the lead |

### Wishes that were wrong

- A Pi's parts in `bcm2835`; the memory in the object; `start_hub`, `hub.meet` and
  `controller.meet`: see "Alternatives".
- `card.link_change(stop)` as a member: it would be written four times (item 8).
- `{.vector = 0}`: which vector is the driver's business. The program has a message to
  give.
- "A clock in `init`" for `nvme`. With one, `init` would hold the core for up to 127 s,
  twice.
- "The interrupt in `init`, as `virtio` has it", for `dwc2` and `sdhci`. A Pi's lines are
  held until they are served, so an argument is not enough; it takes item 4.

## Consequences

The report on a PC's drives loses its guard, its struct and its idle source. A keyboard in
any socket goes from about 70 lines to three. A program that has to choose keeps every
call that it has today.

An image that uses none of this must not change by a byte. That is measured after each
step on `hello_web`, `web_app_rpi_3b_lan` and `kernel_sd_pci_demo`; a step that cannot
reach zero comes back to this record. The time that `nvme` keeps for each request is in
the type that has a limit, and `nvme::device` stays as it is.

A `usb::sockets` has the controller to itself. A program that runs `hub_path` or
enumerates beside it breaks both, and nothing notices. The headers will say so.

An xHCI card that is pulled out of a running PC keeps its buffers for good, as today: its
registers read all ones, which proves nothing about its DMA. The `wedged()` driver says
it.

We revisit item 6 when a program without a file system needs a drive that comes back by
itself, item 8's quarter of a second when somebody needs less, and item 12 when a person
with a mute device on a full hub is annoyed.

## Evidence

Nothing is built, and nothing measured. No real PC, controller or Pi has run any of this:
the interrupts of items 3 and 4 will have been seen on QEMU only, and `lan95xx` not even
there. These numbers go here:

- `nvme`: a drive that needs 20 s to get ready while another task runs; one that goes mute
  at each step of the start and at each request; an answer whose interrupt was lost; a
  pull at each step; a flush after each kind of end. As many expiries as places, and one
  more;
- `usb::sockets`, by one contract over the models of `usb`, `xhci` and `dwc2`: two hubs,
  one behind the other; a hub pulled out with a stick at work behind it; a mute device on
  a hub and the time until its neighbour is told; a refused frame at each step; a stop at
  each step; 127 addresses in use;
- a stick that is exchanged for another during a write, and what `fat::drive` then does;
- the frame of a hub that waits, and of each task here, with both compilers;
- footprint: the three images above +0, and each target program against the guide's
  program that it replaces;
- the processor's wake-ups for each second of an idle program, on QEMU, with `no_sleep`
  and with an interrupt.
